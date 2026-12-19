//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// collector::write_heap_snapshot and heap_snapshot: the live heap as a
// Chrome DevTools heap snapshot. A known small graph gives exactly its
// nodes, edges and roots; every snapshot made here is held to the
// invariants of V8's format, here in C++ and by tests/core/heap_snapshot_check.py.
#include <tests/source_root.h>
#include <tests/types.h>
#include <tests/common/capped_run.h>
#include <tests/common/temp_dir.h>
#include <tests/common/type_name.h>
#include <src/core/detail/heap_snapshot.h>   // the snapshot's ids, the library's own header

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <memory>
#include <sstream>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

#include <unistd.h>

namespace snapshot_test {
    struct Leaf {
        int value = 7;
    };

    struct Pair {
        tracked_ptr<Pair> other;
        int tag = 0;
    };

    struct Unreached {
        long value = 1;
    };

    struct Two {
        tracked_ptr<Leaf> first;
        tracked_ptr<Leaf> second;
    };

    // A JSON value: what the tests read the snapshot back with (core has
    // no JSON of its own; the encoding module stays out of its tests)
    struct Value {
        enum Kind { Null, Bool, Number, String, Array, Object } kind = Null;
        double number = 0;
        uint64_t integer = 0;
        std::string text;
        std::vector<Value> items;
        std::vector<std::pair<std::string, Value>> members;

        const Value& operator[](const std::string& key) const {
            static const Value none;
            for (auto& [k, v] : members) {
                if (k == key) {
                    return v;
                }
            }
            return none;
        }
    };

    struct Parser {
        const char* p;
        const char* end;
        bool ok = true;

        void space() {
            while (p < end && (*p == ' ' || *p == '\n' || *p == '\r' || *p == '\t')) {
                ++p;
            }
        }

        bool eat(char c) {
            space();
            if (p < end && *p == c) {
                ++p;
                return true;
            }
            return false;
        }

        std::string quoted() {
            std::string out;
            if (!eat('"')) {
                ok = false;
                return out;
            }
            while (p < end && *p != '"') {
                if (*p == '\\') {
                    ++p;
                    if (p >= end) {
                        break;
                    }
                    char c = *p++;
                    switch (c) {
                        case 'n': out += '\n'; break;
                        case 't': out += '\t'; break;
                        case 'r': out += '\r'; break;
                        case 'b': out += '\b'; break;
                        case 'f': out += '\f'; break;
                        case 'u': {
                            if (end - p < 4) {
                                ok = false;
                                return out;
                            }
                            unsigned v = std::stoul(std::string(p, 4), nullptr, 16);
                            p += 4;
                            out += char(v);   // the snapshot escapes control characters only
                            break;
                        }
                        default: out += c; break;
                    }
                } else {
                    out += *p++;
                }
            }
            if (p >= end) {
                ok = false;
                return out;
            }
            ++p;
            return out;
        }

        Value value() {
            Value v;
            space();
            if (p >= end) {
                ok = false;
                return v;
            }
            if (*p == '{') {
                ++p;
                v.kind = Value::Object;
                if (eat('}')) {
                    return v;
                }
                do {
                    auto key = quoted();
                    if (!eat(':')) {
                        ok = false;
                        return v;
                    }
                    v.members.emplace_back(key, value());
                } while (ok && eat(','));
                ok = ok && eat('}');
            } else if (*p == '[') {
                ++p;
                v.kind = Value::Array;
                if (eat(']')) {
                    return v;
                }
                do {
                    v.items.push_back(value());
                } while (ok && eat(','));
                ok = ok && eat(']');
            } else if (*p == '"') {
                v.kind = Value::String;
                v.text = quoted();
            } else if (*p == 't' || *p == 'f' || *p == 'n') {
                size_t n = *p == 'f' ? 5 : 4;
                v.kind = *p == 'n' ? Value::Null : Value::Bool;
                p += std::min<size_t>(n, size_t(end - p));
            } else {
                v.kind = Value::Number;
                const char* begin = p;
                bool integral = true;
                while (p < end && (std::isdigit((unsigned char)*p) || *p == '-' || *p == '+' || *p == '.' || *p == 'e' || *p == 'E')) {
                    integral = integral && std::isdigit((unsigned char)*p);
                    ++p;
                }
                if (p == begin) {
                    ok = false;
                    return v;
                }
                std::string digits(begin, p);
                v.number = std::stod(digits);
                v.integer = integral ? std::stoull(digits) : 0;
            }
            return v;
        }
    };

    Value parse_json(const std::string& text, bool& ok) {
        Parser parser{text.data(), text.data() + text.size()};
        Value v = parser.value();
        parser.space();
        ok = parser.ok && parser.p == parser.end;
        return v;
    }

    // The invariants of V8's format that a reader relies on: the arrays
    // of fields whole, every edge's node a node's first field, the edges
    // of all nodes adding up, every string index in range
    ::testing::AssertionResult well_formed(const Value& doc) {
        auto& meta = doc["snapshot"]["meta"];
        auto nf = meta["node_fields"].items.size();
        auto ef = meta["edge_fields"].items.size();
        if (nf != 7 || ef != 3) {
            return ::testing::AssertionFailure() << "fields " << nf << ", " << ef;
        }
        auto& nodes = doc["nodes"].items;
        auto& edges = doc["edges"].items;
        auto& strings = doc["strings"].items;
        auto node_types = meta["node_types"].items[0].items.size();
        auto edge_types = meta["edge_types"].items[0].items;
        if (nodes.size() % nf || nodes.size() / nf != doc["snapshot"]["node_count"].integer) {
            return ::testing::AssertionFailure() << "nodes " << nodes.size() << " for node_count " << doc["snapshot"]["node_count"].integer;
        }
        if (edges.size() % ef || edges.size() / ef != doc["snapshot"]["edge_count"].integer) {
            return ::testing::AssertionFailure() << "edges " << edges.size() << " for edge_count " << doc["snapshot"]["edge_count"].integer;
        }
        uint64_t edge_sum = 0;
        for (size_t i = 0; i < nodes.size(); i += nf) {
            if (nodes[i].integer >= node_types) {
                return ::testing::AssertionFailure() << "node type " << nodes[i].integer;
            }
            if (nodes[i + 1].integer >= strings.size()) {
                return ::testing::AssertionFailure() << "node name " << nodes[i + 1].integer;
            }
            edge_sum += nodes[i + 4].integer;
        }
        if (edge_sum * ef != edges.size()) {
            return ::testing::AssertionFailure() << "edge_count sum " << edge_sum << " for " << edges.size() / ef << " edges";
        }
        for (size_t i = 0; i < edges.size(); i += ef) {
            auto type = edges[i].integer;
            if (type >= edge_types.size()) {
                return ::testing::AssertionFailure() << "edge type " << type;
            }
            auto& name = edge_types[type].text;
            if (name != "element" && name != "hidden" && edges[i + 1].integer >= strings.size()) {
                return ::testing::AssertionFailure() << "edge name " << edges[i + 1].integer;
            }
            auto to = edges[i + 2].integer;
            if (to % nf || to >= nodes.size()) {
                return ::testing::AssertionFailure() << "to_node " << to;
            }
        }
        for (auto& s : strings) {
            if (s.kind != Value::String) {
                return ::testing::AssertionFailure() << "a string that is not one";
            }
        }
        return ::testing::AssertionSuccess();
    }

    // The snapshot as nodes and edges by name
    struct Snapshot {
        struct Edge {
            std::string type;
            std::string name;   // a string edge's name
            uint64_t index;     // an element's index
            size_t to;          // the node's ordinal
        };

        struct Node {
            std::string type;
            std::string name;
            uint64_t id;
            uint64_t size;
            std::vector<Edge> edges;
        };

        std::vector<Node> nodes;

        const Node* by_id(const void* object) const {
            auto id = detail::HeapSnapshot::id_of(object);
            for (auto& n : nodes) {
                if (n.id == id && n.type != "synthetic") {
                    return &n;
                }
            }
            return nullptr;
        }

        const Node* by_name(const std::string& name) const {
            for (auto& n : nodes) {
                if (n.name == name) {
                    return &n;
                }
            }
            return nullptr;
        }

        size_t count(const std::string& name) const {
            size_t c = 0;
            for (auto& n : nodes) {
                c += n.name == name;
            }
            return c;
        }

        // The edges of `from` to `to`
        std::vector<Edge> between(const Node* from, const Node* to) const {
            std::vector<Edge> out;
            for (auto& e : from->edges) {
                if (&nodes[e.to] == to) {
                    out.push_back(e);
                }
            }
            return out;
        }
    };

    Snapshot read_snapshot(const Value& doc) {
        Snapshot s;
        auto& meta = doc["snapshot"]["meta"];
        auto& node_types = meta["node_types"].items[0].items;
        auto& edge_types = meta["edge_types"].items[0].items;
        auto& nodes = doc["nodes"].items;
        auto& edges = doc["edges"].items;
        auto& strings = doc["strings"].items;
        size_t e = 0;
        for (size_t i = 0; i + 7 <= nodes.size(); i += 7) {
            Snapshot::Node n{node_types[nodes[i].integer].text, strings[nodes[i + 1].integer].text, nodes[i + 2].integer, nodes[i + 3].integer, {}};
            for (uint64_t k = 0; k < nodes[i + 4].integer; ++k, e += 3) {
                auto& type = edge_types[edges[e].integer].text;
                bool indexed = type == "element" || type == "hidden";
                n.edges.push_back({type, indexed ? std::string() : strings[edges[e + 1].integer].text, edges[e + 1].integer, size_t(edges[e + 2].integer / 7)});
            }
            s.nodes.push_back(std::move(n));
        }
        return s;
    }

    std::string text_of(const sgcl::string& s) {
        return std::string(s.data(), s.size());
    }

    std::string thread_name(std::thread::id id) {
        std::ostringstream out;
        out << "thread " << id;
        return out.str();
    }

    SGCL_NOINLINE void make_unreached() {
        auto u = make_tracked<Unreached>();
        u->value = 2;
    }

    std::filesystem::path temp_path(const char* name) {
        return sgcl_test::temp_root() / (std::string("sgcl_heap_snapshot_") + std::to_string(::getpid()) + "_" + name);
    }
}

using namespace snapshot_test;

TEST(HeapSnapshot_Tests, AKnownGraph) {
    unique_ptr<Pair> top = make_tracked<Pair>();         // a unique_ptr's object over a cycle of two
    top->other = make_tracked<Pair>();
    top->other->other = make_tracked<Pair>();
    top->other->other->other = top->other;
    unique_ptr<vector<tracked_ptr<Leaf>>> leaves = make_tracked<vector<tracked_ptr<Leaf>>>();
    for (int i : range(3)) {
        leaves->push_back(make_tracked<Leaf>(i));
    }
    auto kept = std::make_unique<root_ptr<Leaf>>(make_tracked<Leaf>());   // a cell in a block, the only holder
    tracked_ptr local = make_tracked<Leaf>();            // held by this frame
    weak_ptr<Leaf> watch = local;
    off_frame(make_unreached);                           // garbage: absent
    // its frame overwritten: the snapshot's own frames take its place, and
    // with the address sanitizer's larger frames (redzones, slots left
    // unwritten) its stale pointer survived in them, a root of the cycle
    // the snapshot runs (the stacks are scanned conservatively)
    collector::clear_stack();

    std::string json = text_of(collector::heap_snapshot());
    bool parsed = false;
    auto doc = parse_json(json, parsed);
    ASSERT_TRUE(parsed);
    ASSERT_TRUE(well_formed(doc));
    auto s = read_snapshot(doc);

    // the synthetic nodes: the root, (GC roots), its three groups
    ASSERT_GE(s.nodes.size(), 5u);
    EXPECT_EQ(s.nodes[0].type, "synthetic");
    ASSERT_EQ(s.nodes[0].edges.size(), 1u);
    EXPECT_EQ(s.nodes[s.nodes[0].edges[0].to].name, "(GC roots)");
    auto gc_roots = s.by_name("(GC roots)");
    auto stack_roots = s.by_name("(Stack roots)");
    auto unique_roots = s.by_name("(unique_ptr objects)");
    auto cell_roots = s.by_name("(root_ptr cells)");
    ASSERT_TRUE(gc_roots && stack_roots && unique_roots && cell_roots);
    EXPECT_EQ(gc_roots->edges.size(), 3u);
    EXPECT_EQ(s.between(gc_roots, stack_roots).size(), 1u);
    EXPECT_EQ(s.between(gc_roots, unique_roots).size(), 1u);
    EXPECT_EQ(s.between(gc_roots, cell_roots).size(), 1u);

    // the cycle: two objects named by their type, the slot as their size, an edge each way at the member's offset.
    // The slot is the type's size, and the type's statistics say so; under the address sanitizer the slot holds
    // a redzone too (page_info.h: SlotSize), which the statistics leave out (they give the type's size)
    size_t pair_size = detail::Page::metadata_of(top->other.get()).object_size;
    EXPECT_EQ(pair_size, detail::PageInfo<Pair>::SlotSize);
    bool listed = false;
    for (auto& t : collector::get_type_statistics()) {
        if (*t.type == typeid(Pair)) {
            listed = true;
#if defined(SGCL_ASAN)
            EXPECT_EQ(t.object_size, sizeof(Pair));
            EXPECT_GT(pair_size, sizeof(Pair));
#else
            EXPECT_EQ(t.object_size, pair_size);
#endif
        }
    }
    EXPECT_TRUE(listed);
    auto root = s.by_id(top.get());
    auto first = s.by_id(top->other.get());
    auto second = s.by_id(top->other->other.get());
    ASSERT_TRUE(root && first && second);
    EXPECT_EQ(first->type, "object");
    EXPECT_EQ(first->name, "snapshot_test::Pair");
    EXPECT_EQ(first->size, pair_size);
    ASSERT_EQ(first->edges.size(), 1u);
    EXPECT_EQ(first->edges[0].type, "property");
    EXPECT_EQ(first->edges[0].name, "+" + std::to_string(offsetof(Pair, other)));
    EXPECT_EQ(&s.nodes[first->edges[0].to], second);
    ASSERT_EQ(second->edges.size(), 1u);
    EXPECT_EQ(&s.nodes[second->edges[0].to], first);
    EXPECT_EQ(s.between(root, first).size(), 1u);
    EXPECT_EQ(s.between(unique_roots, root).size(), 1u);    // a root: the unique_ptr's object
    EXPECT_EQ(s.between(unique_roots, first).size(), 0u);

    // the vector, its buffer, the elements by index
    auto owner = s.by_id(leaves.get());
    ASSERT_TRUE(owner);
    EXPECT_EQ(s.between(unique_roots, owner).size(), 1u);
    const Snapshot::Node* buffer = nullptr;
    for (auto& e : owner->edges) {
        if (s.nodes[e.to].type == "array") {
            buffer = &s.nodes[e.to];
        }
    }
    ASSERT_TRUE(buffer);
    EXPECT_NE(buffer->name.find("Leaf"), std::string::npos);
    EXPECT_NE(buffer->name.find("[]"), std::string::npos);
    ASSERT_EQ(buffer->edges.size(), 3u);                 // the elements; the null slots past the size give none
    for (int i : range(3)) {
        auto leaf = s.by_id((*leaves)[size_t(i)].get());
        ASSERT_TRUE(leaf);
        EXPECT_EQ(leaf->name, "snapshot_test::Leaf");
        auto e = s.between(buffer, leaf);
        ASSERT_EQ(e.size(), 1u);
        EXPECT_EQ(e[0].type, "element");
        EXPECT_EQ(e[0].index, uint64_t(i));
    }

    // the root_ptr's cell: a block of cells under (root_ptr cells), an element edge from it
    auto held = s.by_id(kept->get());
    ASSERT_TRUE(held);
    bool through_cell = false;
    for (auto& e : cell_roots->edges) {
        auto& block = s.nodes[e.to];
        EXPECT_EQ(block.name, "(root_ptr cell block)");
        EXPECT_EQ(block.type, "native");
        for (auto& c : s.between(&block, held)) {
            through_cell = through_cell || c.type == "element";
        }
    }
    EXPECT_TRUE(through_cell);

    // the stack: an edge named by this thread
    auto mine = s.by_id(local.get());
    ASSERT_TRUE(mine);
    auto from_stack = s.between(stack_roots, mine);
    ASSERT_GE(from_stack.size(), 1u);
    EXPECT_EQ(from_stack[0].type, "property");
    EXPECT_EQ(from_stack[0].name, thread_name(std::this_thread::get_id()));
    EXPECT_EQ(from_stack.size(), 1u);                    // one edge per thread and object, however many words

    // the weak pointer's cell: a weak edge, which holds nothing
    bool weak = false;
    for (auto& n : s.nodes) {
        if (n.name == "(weak_ptr cell)") {
            for (auto& e : s.between(&n, mine)) {
                weak = weak || (e.type == "weak" && e.name == "target");
            }
        }
    }
    EXPECT_TRUE(weak);

    // the garbage: absent
    EXPECT_EQ(s.count("snapshot_test::Unreached"), 0u);

    kept.reset();
    detail::cell_allocator.release();                    // the block let go of: the tests after count live objects from zero
}

// An element of two words: the first as an element by its index, the second as "[i]+8"
TEST(HeapSnapshot_Tests, AnElementOfTwoWords) {
    unique_ptr<vector<Two>> pairs = make_tracked<vector<Two>>();
    pairs->push_back(Two{make_tracked<Leaf>(), make_tracked<Leaf>()});
    pairs->push_back(Two{make_tracked<Leaf>(), make_tracked<Leaf>()});
    bool parsed = false;
    auto doc = parse_json(text_of(collector::heap_snapshot()), parsed);
    ASSERT_TRUE(parsed);
    ASSERT_TRUE(well_formed(doc));
    auto s = read_snapshot(doc);
    auto owner = s.by_id(pairs.get());
    ASSERT_TRUE(owner);
    const Snapshot::Node* buffer = nullptr;
    for (auto& e : owner->edges) {
        if (s.nodes[e.to].type == "array") {
            buffer = &s.nodes[e.to];
        }
    }
    ASSERT_TRUE(buffer);
    auto first = s.between(buffer, s.by_id((*pairs)[1].first.get()));
    auto second = s.between(buffer, s.by_id((*pairs)[1].second.get()));
    ASSERT_EQ(first.size(), 1u);
    ASSERT_EQ(second.size(), 1u);
    EXPECT_EQ(first[0].type, "element");
    EXPECT_EQ(first[0].index, 1u);
    EXPECT_EQ(second[0].type, "property");
    EXPECT_EQ(second[0].name, "[1]+" + std::to_string(offsetof(Two, second)));
}

// The ids come from the addresses: the same object keeps its id from one
// snapshot to the next, and no two objects share one
TEST(HeapSnapshot_Tests, IdsAreStableAndUnique) {
    unique_ptr<Pair> a = make_tracked<Pair>();
    bool parsed = false;
    auto one = read_snapshot(parse_json(text_of(collector::heap_snapshot()), parsed));
    ASSERT_TRUE(parsed);
    auto two = read_snapshot(parse_json(text_of(collector::heap_snapshot()), parsed));
    ASSERT_TRUE(parsed);
    auto x = one.by_id(a.get());
    auto y = two.by_id(a.get());
    ASSERT_TRUE(x && y);
    EXPECT_EQ(x->id, y->id);
    EXPECT_EQ(x->id % 2, 0u);                            // objects even, the synthetic nodes odd
    std::vector<uint64_t> ids;
    for (auto& n : one.nodes) {
        ids.push_back(n.id);
    }
    std::sort(ids.begin(), ids.end());
    EXPECT_EQ(std::adjacent_find(ids.begin(), ids.end()), ids.end());
}

// The synthetic nodes are there whatever the heap holds: the root, (GC
// roots) and its three groups first, in that order
TEST(HeapSnapshot_Tests, TheSyntheticNodesFirst) {
    bool parsed = false;
    auto doc = parse_json(text_of(collector::heap_snapshot()), parsed);
    ASSERT_TRUE(parsed);
    ASSERT_TRUE(well_formed(doc));
    auto s = read_snapshot(doc);
    ASSERT_GE(s.nodes.size(), 5u);
    const char* names[] = {"", "(GC roots)", "(Stack roots)", "(unique_ptr objects)", "(root_ptr cells)"};
    for (int i : range(5)) {
        EXPECT_EQ(s.nodes[size_t(i)].type, "synthetic");
        EXPECT_EQ(s.nodes[size_t(i)].name, names[i]);
        EXPECT_EQ(s.nodes[size_t(i)].id, uint64_t(2 * i + 1));
        EXPECT_EQ(s.nodes[size_t(i)].size, 0u);
    }
    for (size_t i = 5; i < s.nodes.size(); ++i) {
        EXPECT_NE(s.nodes[i].type, "synthetic");
    }
    EXPECT_EQ(doc["trace_function_infos"].kind, Value::Array);
    EXPECT_EQ(doc["locations"].kind, Value::Array);
}

// The file: the same format, read by Python's json too
TEST(HeapSnapshot_Tests, WrittenToAFileAndCheckedByPython) {
    unique_ptr<Pair> a = make_tracked<Pair>();
    a->other = make_tracked<Pair>();
    auto path = temp_path("file.heapsnapshot");
    auto written = collector::write_heap_snapshot(string(path.string()));
    ASSERT_TRUE(written.has_value()) << written.error().message();
    std::ifstream in(path, std::ios::binary);
    std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    bool parsed = false;
    auto doc = parse_json(text, parsed);
    ASSERT_TRUE(parsed);
    EXPECT_TRUE(well_formed(doc));
    EXPECT_TRUE(read_snapshot(doc).by_id(a->other.get()));
    // python3 under the tests' time cap (DESIGN 1604): 30 s for the probe,
    // 120 s for the check of one snapshot; a run the cap ended fails the
    // test as a dropped query
    const sgcl_test::capped_run probe = sgcl_test::run_capped("python3 -c 'import json'", 30);
    if (probe.capped || probe.status != 0) {
        std::filesystem::remove(path);
        if (probe.capped) {
            FAIL() << "a dropped query: python3's probe past its cap of 30 s";
        }
        GTEST_SKIP() << "no python3";
    }
    auto script = source_root() / "tests/core/heap_snapshot_check.py";
    std::string cmd = "python3 '" + script.string() + "' '" + path.string() + "' --no-internal-names";
    const sgcl_test::capped_run checked = sgcl_test::run_capped(cmd, 120, {.merge_err = true});
    const std::string& out = checked.out;
    EXPECT_FALSE(checked.capped) << "a dropped query: " << cmd << " past its cap of 120 s";
    EXPECT_EQ(checked.status, 0) << out;
    EXPECT_NE(out.find("ok"), std::string::npos) << out;
    std::filesystem::remove(path);
}

// A path that cannot be opened: the system's error, nothing written
TEST(HeapSnapshot_Tests, APathThatCannotBeOpened) {
    auto path = temp_path("no_such_directory") / "heap.heapsnapshot";
    auto written = collector::write_heap_snapshot(string(path.string()));
    ASSERT_FALSE(written.has_value());
    EXPECT_EQ(written.error(), error_code(ENOENT, std::system_category()));
    EXPECT_FALSE(std::filesystem::exists(path));
    auto empty = collector::write_heap_snapshot(string());
    ASSERT_FALSE(empty.has_value());
    EXPECT_EQ(empty.error(), error_code(ENOENT, std::system_category()));
}

// Taken while other threads allocate and change their structures: every
// snapshot well formed, the collector running on after each
TEST(HeapSnapshot_Tests, WhileOtherThreadsAllocate) {
    std::atomic<bool> stop = false;
    std::vector<std::thread> threads;
    for (int t : range(3)) {
        threads.emplace_back([&stop, t] {
            tracked_ptr<Pair> head;
            unsigned n = 0;
            while (!stop.load(std::memory_order_relaxed)) {
                tracked_ptr p = make_tracked<Pair>();
                p->other = head;
                p->tag = t;
                head = (++n % 1000) ? p : tracked_ptr<Pair>();   // a list that grows and is let go of
            }
        });
    }
    for (int i : range(5)) {
        bool parsed = false;
        auto doc = parse_json(text_of(collector::heap_snapshot()), parsed);
        ASSERT_TRUE(parsed) << i;
        EXPECT_TRUE(well_formed(doc)) << i;
    }
    stop = true;
    for (auto& t : threads) {
        t.join();
    }
    EXPECT_TRUE(collector::force_collect(true));
}

// A string is a `string` node named by its text, cut at 1024 bytes on a
// character's boundary, where the options ask for the text; with strings =
// false, and with no options (DESIGN 1650), it is "(string)" and its text is
// nowhere in the JSON. No name of the library's detail namespaces
// anywhere.
TEST(HeapSnapshot_Tests, StringsAndTheirText) {
    sgcl::string text = "a string in the heap, held by this frame";
    sgcl::string longer(std::string(5000, 'y'));
    bool parsed = false;
    std::string json = text_of(collector::heap_snapshot({.strings = true}));
    auto doc = parse_json(json, parsed);
    ASSERT_TRUE(parsed);
    ASSERT_TRUE(well_formed(doc));
    auto s = read_snapshot(doc);
    auto node = s.by_name(std::string(text.data(), text.size()));
    ASSERT_TRUE(node);
    EXPECT_EQ(node->type, "string");
    EXPECT_GE(node->size, text.size());
    bool held = false;
    for (auto& e : s.by_name("(Stack roots)")->edges) {
        held = held || &s.nodes[e.to] == node;
    }
    EXPECT_TRUE(held);
    EXPECT_TRUE(s.by_name(std::string(1024, 'y')));      // the first 1024 bytes
    EXPECT_FALSE(s.by_name(std::string(5000, 'y')));
    EXPECT_EQ(json.find("sgcl::detail"), std::string::npos);
    EXPECT_EQ(json.find("detail::"), std::string::npos);

    std::string hidden = text_of(collector::heap_snapshot(collector::heap_snapshot_options{.strings = false}));
    auto doc2 = parse_json(hidden, parsed);
    ASSERT_TRUE(parsed);
    ASSERT_TRUE(well_formed(doc2));
    auto s2 = read_snapshot(doc2);
    EXPECT_EQ(hidden.find("a string in the heap"), std::string::npos);
    EXPECT_EQ(hidden.find("yyyy"), std::string::npos);
    size_t strings = 0;
    for (auto& n : s2.nodes) {
        if (n.type == "string") {
            ++strings;
            EXPECT_EQ(n.name, "(string)");
        }
    }
    EXPECT_GE(strings, 2u);

    auto path = temp_path("strings.heapsnapshot");
    ASSERT_TRUE(collector::write_heap_snapshot(sgcl::string(path.string()), collector::heap_snapshot_options{.strings = false}).has_value());
    std::ifstream in(path, std::ios::binary);
    std::string file((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    EXPECT_EQ(file.find("a string in the heap"), std::string::npos);
    std::filesystem::remove(path);
}

// A snapshot made without options, in either form, holds no text of a string
// of the program (DESIGN 1650: RULES section 4 "Secure defaults"), its
// strings' nodes named "(string)": a short string, one past the classes'
// slots (a buffer of its own), a wide one, of which a snapshot shows as many
// of its units' bytes as it has units (here the first 8 of 16, the bytes of a
// text), and one held by an object. The
// same heap asked for with {.strings = true} holds each, so the case is
// reached
TEST(HeapSnapshot_Tests, NoStringsTextWithoutOptions) {
    struct Account {
        sgcl::string password;
    };
    sgcl::string token = "token-9f31c2";
    sgcl::string big(std::string(80000, 'q'));
    const char wide_bytes[] = "wide-5c0d81ba4e7";   // 16 characters: 8 units
    char16_t units[8];
    std::memcpy(units, wide_bytes, sizeof units);
    sgcl::u16string wide(std::u16string_view(units, 8));
    unique_ptr<Account> account = make_tracked<Account>();
    account->password = sgcl::string("hunter2-in-the-heap");
    EXPECT_FALSE(collector::heap_snapshot_options().strings);

    auto path = temp_path("default.heapsnapshot");
    ASSERT_TRUE(collector::write_heap_snapshot(sgcl::string(path.string())).has_value());
    std::ifstream in(path, std::ios::binary);
    const std::string file((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    std::filesystem::remove(path);
    const std::string json = text_of(collector::heap_snapshot());
    for (const std::string* made : {&json, &file}) {
        for (const char* text : {"token-9f31c2", "qqqq", "wide-5c0", "81ba4e7", "hunter2-in-the-heap"}) {
            EXPECT_EQ(made->find(text), std::string::npos) << (made == &json ? "heap_snapshot: " : "write_heap_snapshot: ") << text;
        }
        bool parsed = false;
        auto doc = parse_json(*made, parsed);
        ASSERT_TRUE(parsed);
        size_t strings = 0;
        for (auto& n : read_snapshot(doc).nodes) {
            if (n.type == "string") {
                ++strings;
                EXPECT_EQ(n.name, "(string)");
            }
        }
        EXPECT_GE(strings, 4u);
    }

    const std::string asked = text_of(collector::heap_snapshot({.strings = true}));
    for (const char* text : {"token-9f31c2", "qqqq", "wide-5c0", "hunter2-in-the-heap"}) {
        EXPECT_NE(asked.find(text), std::string::npos) << text;
    }
    EXPECT_EQ(token.size() + big.size() + wide.size() + account->password.size(), 12u + 80000u + 8u + 19u);
}

// A string past the string classes' slots (a page's room) is a buffer of
// bytes of its own (StringByte[]), here made by the program's inline code
// (string_data.h: StringMaker::make_buffer): a `string` node named by its
// text too, as the slots are (StringsAndTheirText). In the shared build
// (SGCL_SHARED) the buffer the program made carries the program's typeinfo
// of that hidden type, unique per image (DESIGN 580; the statistics hold a
// StringByte[] row per image), and HeapSnapshot::_is_string compared it
// with the library's by == (fix-socks5-shared's finding: the text of a
// 200 KB string was not in the snapshot); detail::same_type there (589).
TEST(HeapSnapshot_Tests, ALongStringTheProgramMadeIsAString) {
    sgcl::string big(std::string(200000, 'z'));
    bool buffer = false;
    for (auto& s : collector::get_type_statistics()) {
        buffer = buffer || (s.buffers && s.live_objects && is_type(s.type, typeid(detail::StringByte[])));
    }
    ASSERT_TRUE(buffer) << "the string is not a buffer of bytes: the case is not reached";
    std::string json = text_of(collector::heap_snapshot({.strings = true}));
    EXPECT_NE(json.find(std::string(1024, 'z')), std::string::npos) << "the program's long string is not a string node";
    EXPECT_EQ(big.size(), 200000u);
}

// A long string (a buffer of StringByte, a range of pages) and the string
// made of its whole slice are one `string` node, the same object (DESIGN
// 679; before it, two nodes of the same text: the second a copy)
TEST(HeapSnapshot_Tests, AStringOfTheWholeOfALongStringIsOneNode) {
    std::string text(70000, 'v');
    text.replace(0, 18, "one long string 679");
    sgcl::string big(text);
    sgcl::string same(big.as_slice());
    bool parsed = false;
    auto s = read_snapshot(parse_json(text_of(collector::heap_snapshot({.strings = true})), parsed));
    ASSERT_TRUE(parsed);
    const std::string name = text.substr(0, 1024);
    ASSERT_TRUE(s.by_name(name)) << "the long string is not a string node: the case is not reached";
    EXPECT_EQ(s.by_name(name)->type, "string");
    EXPECT_GE(s.by_name(name)->size, text.size());
    EXPECT_EQ(s.count(name), 1u);
    EXPECT_EQ(same.object(), big.object());
}

// The text as valid UTF-8: a byte that is not, or a sequence cut at the
// end, as U+FFFD; the limit never splits a character
TEST(HeapSnapshot_Tests, TheTextIsValidUtf8) {
    auto prefix = [](std::string_view s, size_t limit) {
        return detail::HeapSnapshot::utf8_prefix(reinterpret_cast<const unsigned char*>(s.data()), s.size(), limit);
    };
    const std::string fffd = "\xEF\xBF\xBD";
    EXPECT_EQ(prefix("", 10), "");
    EXPECT_EQ(prefix("abc", 10), "abc");
    EXPECT_EQ(prefix("abc", 2), "ab");
    EXPECT_EQ(prefix("a\xC3\xA9", 10), "a\xC3\xA9");
    EXPECT_EQ(prefix("a\xC3\xA9", 2), "a");                              // the character does not fit: left out
    EXPECT_EQ(prefix("a\xFF" "b", 10), "a" + fffd + "b");
    EXPECT_EQ(prefix("a\xC3", 10), "a" + fffd);                         // cut at the end
    EXPECT_EQ(prefix("\xC0\xAF", 10), fffd + fffd);                     // overlong
    EXPECT_EQ(prefix("\xED\xA0\x80", 10), fffd + fffd + fffd);          // a surrogate
    EXPECT_EQ(prefix("\xF0\x9F\x98\x80", 10), "\xF0\x9F\x98\x80");
    EXPECT_EQ(prefix("\xF4\x90\x80\x80", 20), fffd + fffd + fffd + fffd);   // past U+10FFFF
    EXPECT_EQ(prefix(std::string_view("a\0b", 3), 10), std::string("a\0b", 3));
}

// The names: the library's strings by their aliases, its own types by
// what they are, no detail namespace left
TEST(HeapSnapshot_Tests, ReadableNames) {
    using H = detail::HeapSnapshot;
    EXPECT_EQ(H::readable("sgcl::basic_string<char, std::char_traits<char>> []"), "sgcl::string []");
    EXPECT_EQ(H::readable("sgcl::tracked_ptr<sgcl::detail::HashNodeBase> []"), "(hash table buckets)");
    EXPECT_EQ(H::readable("sgcl::detail::FrameWord []"), "(coroutine frame)");
    EXPECT_EQ(H::readable("sgcl::detail::HashNode<std::pair<int const, sgcl::basic_string<char, std::char_traits<char>>>>"),
              "(hash table node of std::pair<int const, sgcl::string>)");
    EXPECT_EQ(H::readable("sgcl::detail::DequeBlock<int, 1024ul>"), "(deque block of int)");
    EXPECT_EQ(H::readable("sgcl::detail::ValueNode<main::$_0>"), "(boxed main::$_0)");
    EXPECT_EQ(H::readable("sgcl::immutable::detail::HamtNode<std::pair<int const, int>, 1u>"), "(immutable map node of std::pair<int const, int>)");
    EXPECT_EQ(H::readable("sgcl::detail::Unknown<int>"), "(sgcl internal Unknown<int>)");
    EXPECT_EQ(H::readable("sgcl::vector<sgcl::detail::Thing>"), "sgcl::vector<Thing>");
    EXPECT_EQ(H::readable("snapshot_test::Leaf"), "snapshot_test::Leaf");
}
