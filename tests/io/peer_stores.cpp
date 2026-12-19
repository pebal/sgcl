//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// io: the table of peer stores (package 1270, tests/common/peer_stores.h): a
// row for every store rules_lint G6 lists in io, held to the lint's list by
// tests/tools/peer_stores_test.py. A pattern's compiled tables, a watched
// tree's snapshot and a terminal's history are read at n and at 4n units:
// the work counted, the bytes per unit in Debug, the bound against its limit.
#include <tests/types.h>
#include <tests/common/peer_stores.h>
#include <src/io/watch_snapshot.h>   // the snapshot's builder (the library's, as tests/io/watch.cpp reads it)

#include <cstdio>
#include <string>

namespace {
    using peer_stores::source;
    namespace d = sgcl::io::detail;

    // ---- a pattern's alternatives and their parts: "{a0,a1,...}/b/c..."
    std::string alternatives(size_t n) {
        std::string p = "{";
        for (size_t i = 0; i < n; ++i) {
            p += (i ? ",a" : "a") + std::to_string(i);
        }
        return p + "}";
    }

    std::string parts(size_t n) {
        std::string p;
        for (size_t i = 0; i < n; ++i) {
            p += (i ? "/p" : "p") + std::to_string(i % 10);
        }
        return p;
    }

    bool parses(const std::string& p) {
        return io::glob_pattern::parse(string(p)).has_value();
    }

    // ---- n parts of one alternative with a wildcard each, distinct: a
    // form a part string, a span a run of '*'
    std::string wild_parts(size_t n) {
        std::string p;
        for (size_t i = 0; i < n; ++i) {
            p += (i ? "/w" : "w") + std::to_string(i) + "*";
        }
        return p;
    }

    // the bounds: GlobMaxAlternatives (1024) alternatives, GlobMaxComponents (65 536) parts together
    void refusals() {
        EXPECT_TRUE(parses(alternatives(d::GlobMaxAlternatives)));
        EXPECT_FALSE(parses(alternatives(d::GlobMaxAlternatives + 1)));
        EXPECT_TRUE(parses(parts(1000)));
        EXPECT_FALSE(parses(parts(d::GlobMaxComponents + 1)));
    }

    // ONE alternative of n parts
    void glob_parts(const peer_stores::row& r) {
        refusals();
        peer_stores::work(r, parts, parses, linearity::Options{.n = 2000, .max_n = size_t(1) << 15});
        // Debug 2026-11-12: 15.7 B of peak and 18.8 B allocated a unit (n = 2000 against 4n); the bound those
        // figures times 1.5 (the peak) and 1.25 (allocated), rounded up to 8
        peer_stores::memory(r, parts, parses,
                            memory_linearity::Options{.n = 2000, .peak_per_unit = 24, .allocated_per_unit = 24});
    }

    // n alternatives of one part each (1024 at most: n up to 256)
    void glob_alternatives(const peer_stores::row& r) {
        refusals();
        peer_stores::work(r, alternatives, parses, linearity::Options{.n = 200, .max_n = 1024});
        // Debug 2026-11-12: 272.5 B of peak and 412.4 B allocated a unit (n = 200 against 4n); the bound those
        // figures times 1.5 (the peak) and 1.25 (allocated), rounded up to 8
        peer_stores::memory(r, alternatives, parses,
                            memory_linearity::Options{.n = 200, .peak_per_unit = 416, .allocated_per_unit = 520});
    }

    // ONE pattern's forms and spans: n parts with a wildcard
    void glob_forms(const peer_stores::row& r) {
        refusals();
        EXPECT_TRUE(parses(wild_parts(1000)));
        EXPECT_FALSE(parses(wild_parts(d::GlobMaxComponents + 1)));
        peer_stores::work(r, wild_parts, parses, linearity::Options{.n = 2000, .max_n = size_t(1) << 15});
        // Debug 2026-11-12: 94.4 B of peak and 103.0 B allocated a unit (n = 2000 against 4n); the bound those
        // figures times 1.5 (the peak) and 1.25 (allocated), rounded up to 8
        peer_stores::memory(r, wild_parts, parses,
                            memory_linearity::Options{.n = 2000, .peak_per_unit = 144, .allocated_per_unit = 136});
    }

    // ---- ONE pattern's classes: "[Ā-ā][Ă-ă]..." in one component, each a
    // class and a range past code point 127 (the ranges kept apart from the
    // ASCII bits)
    std::string utf8(char32_t c) {
        std::string o;
        if (c < 0x800) {
            o += char(0xC0 | (c >> 6));
            o += char(0x80 | (c & 0x3F));
        } else {
            o += char(0xE0 | (c >> 12));
            o += char(0x80 | ((c >> 6) & 0x3F));
            o += char(0x80 | (c & 0x3F));
        }
        return o;
    }

    std::string classes(size_t n) {
        std::string p;
        for (size_t i = 0; i < n; ++i) {
            const char32_t c = char32_t(0x100 + 2 * (i % 0x3000));
            p += "[" + utf8(c) + "-" + utf8(c + 1) + "]";
        }
        return p;
    }

    void class_tables(const peer_stores::row& r) {
        // the bound: a class a '[' of the pattern, a range a '-' in it: the pattern's own bytes
        EXPECT_TRUE(parses(classes(100)));
        peer_stores::work(r, classes, parses, linearity::Options{.n = 1000, .max_n = size_t(1) << 15});
        // Debug 2026-11-12: 105.9 B of peak and 119.6 B allocated a unit (n = 1000 against 4n); the bound those
        // figures times 1.5 (the peak) and 1.25 (allocated), rounded up to 8
        peer_stores::memory(r, classes, parses,
                            memory_linearity::Options{.n = 1000, .peak_per_unit = 160, .allocated_per_unit = 152});
    }

    // ---- a watched tree's snapshot: n entries in the order of a listing
    std::vector<std::string> listing(size_t n) {
        std::vector<std::string> v;
        v.reserve(n);
        char name[32];
        for (size_t i = 0; i < n; ++i) {
            std::snprintf(name, sizeof name, "f%09zu", i);
            v.emplace_back(name);
        }
        return v;
    }

    size_t snapshot(const std::vector<std::string>& names, size_t budget) {
        d::WatchBuilder b(budget);
        for (auto& n : names) {
            if (!b.add(n, 1, 0, 0, 0, 0)) {
                break;
            }
        }
        auto s = b.finish();
        return s.valid ? s.nodes.size() : 0;
    }

    void watch_nodes(const peer_stores::row& r) {
        // the bound: WatchSnapshotBudget (32 MiB) of entries and path bytes; past it no snapshot is kept
        EXPECT_EQ(snapshot(listing(1000), d::WatchSnapshotBudget), 1000u);
        EXPECT_EQ(snapshot(listing(1000), 1000 * sizeof(d::WatchNode) / 2), 0u);   // over: none kept
        auto whole = [](const std::vector<std::string>& v) { return snapshot(v, d::WatchSnapshotBudget); };
        peer_stores::work(r, listing, whole, linearity::Options{.n = 5000, .max_n = size_t(1) << 18});
        // Debug 2026-11-12: 106.1 B of peak and 174.1 B allocated a unit (n = 5000 against 4n); the bound those
        // figures times 1.5 (the peak) and 1.25 (allocated), rounded up to 8
        peer_stores::memory(r, listing, whole,
                            memory_linearity::Options{.n = 5000, .peak_per_unit = 160, .allocated_per_unit = 224});
    }

    // ---- a terminal's lines (an SSH channel's, a pty's master) kept as the history
    std::string lines(size_t n) {
        std::string s;
        for (size_t i = 0; i < n; ++i) {
            s += "line " + std::to_string(i) + "\r";
        }
        return s;
    }

    size_t history_after(const std::string& text, size_t most) {
        io::buffer in;
        (void)in.write(string(text));
        io::buffer out;
        io::line_editor ed(in, out, 80, {.history_size = most});
        for (;;) {
            auto l = ed.read_line();
            if (!l || !*l) {
                break;
            }
        }
        return ed.history().size();
    }

    void history(const peer_stores::row& r) {
        // the bound: line_editor_options::history_size (1000 by default), the oldest dropped past it
        EXPECT_EQ(history_after(lines(100), 1000), 100u);
        EXPECT_EQ(history_after(lines(400), 100), 100u);
        auto read = [](const std::string& t) { return history_after(t, 100); };
        peer_stores::work(r, lines, read, linearity::Options{.n = 500, .max_n = size_t(1) << 15});
        // Debug 2026-11-12: 565.6 B of peak and 947.7 B allocated a unit (n = 500 against 4n); the bound those
        // figures times 1.5 (the peak) and 1.25 (allocated), rounded up to 8
        peer_stores::memory(r, lines, read,
                            memory_linearity::Options{.n = 500, .peak_per_unit = 856, .allocated_per_unit = 1192});
    }

    using peer_stores::grows;

    const peer_stores::row Rows[] = {
        // a command's pipes and copiers: the three standard streams the program asks for
        {"sgcl::io::command::_child_ends", source::program, grows::stores, "three: the standard input, output and error",
         "the program's own command", {}, {}},
        {"sgcl::io::command::_pipes", source::program, grows::stores, "three: the standard input, output and error",
         "the program's own command", {}, {}},
        {"sgcl::io::command::_copies", source::program, grows::stores, "three: a copier a standard stream",
         "the program's own command", {}, {}},
        // a glob pattern compiled (a pattern from outside is parsed: io::glob_pattern::parse): a state a pattern,
        // its alternatives, each with its parts; one GlobForms (forms, spans, classes) a pattern
        {"sgcl::io::detail::GlobAlternative::parts", source::input, grows::both,
         "GlobMaxComponents (65 536) components of all the alternatives together (sgcl/io/glob.h)",
         "one pattern, one compile", {&glob_parts}, {&glob_alternatives}},
        {"sgcl::io::detail::GlobState::alternatives", source::input, grows::one_store,
         "GlobMaxAlternatives (1024) (sgcl/io/glob.h)", "one pattern, one compile", {&glob_alternatives}, {}},
        // the memory file system: the program's calls, or a server's over it, make its directories
        {"sgcl::io::detail::MemoryNode::entries", source::program, grows::both,
         "none in the library: an entry a name linked or made. A server the program runs over the tree (webdav, "
         "sftp) bounds one request (a body, a copy), not what a peer adds in all; the program serving it bounds that",
         "none: the program's tree, whoever writes it", {}, {}},
        // a pattern's classes and forms, compiled from its text
        {"sgcl::io::path::detail::ElementClasses::classes", source::input, grows::one_store,
         "a class a '[' of the pattern: the pattern's bytes", "one pattern, one compile", {&class_tables}, {}},
        {"sgcl::io::path::detail::ElementClasses::ranges", source::input, grows::one_store,
         "a range a '-' of a class: the pattern's bytes", "one pattern, one compile", {&class_tables}, {}},
        {"sgcl::io::detail::GlobForms::spans", source::input, grows::one_store,
         "a span a run of '*' or a class: the pattern's bytes, GlobMaxComponents parts", "one pattern, one compile",
         {&glob_forms}, {}},
        {"sgcl::io::detail::GlobForms::forms", source::input, grows::one_store,
         "a form a distinct part with a wildcard, GlobMaxComponents (65 536) parts", "one pattern, one compile",
         {&glob_forms}, {}},
        // a line editor's history: the lines of the terminal at the other end of its streams
        {"sgcl::io::detail::LineEditorState::history", source::input, grows::one_store,
         "line_editor_options::history_size (1000 by default), the oldest dropped",
         "one terminal, one editor of its own", {&history}, {}},
        // the simulation's disk: the program's own file operations, recorded for a crash
        {"sgcl::io::detail::SimInode::entries", source::program, grows::both, "an entry a name the program makes",
         "the program's own operations", {}, {}},
        {"sgcl::io::detail::SimTree::inodes", source::program, grows::one_store, "an inode a file the program makes",
         "the program's own operations", {}, {}},
        {"sgcl::io::detail::SimPending::more", source::program, grows::both, "an inode an operation not yet synced",
         "the program's own operations", {}, {}},
        {"sgcl::io::detail::SimDisk::log", source::program, grows::one_store,
         "an operation not yet synced, emptied at each sync", "the program's own operations", {}, {}},
        {"sgcl::io::detail::SimDisk::pending", source::program, grows::one_store, "an inode an operation not yet synced",
         "the program's own operations", {}, {}},
        {"sgcl::io::detail::SimDisk::namer", source::program, grows::one_store, "a name the program makes",
         "the program's own operations", {}, {}},
        {"sgcl::io::detail::SimDisk::in_dir", source::program, grows::one_store, "an entry a name the program makes",
         "the program's own operations", {}, {}},
        {"sgcl::io::detail::SimDisk::creator", source::program, grows::one_store, "an inode a file the program makes",
         "the program's own operations", {}, {}},
        {"sgcl::io::detail::SimDisk::links", source::program, grows::one_store, "an inode a file the program makes",
         "the program's own operations", {}, {}},
        {"sgcl::io::detail::SimDisk::open_count", source::program, grows::one_store, "an inode a file the program opens",
         "the program's own operations", {}, {}},
        {"sgcl::io::detail::SimDisk::locks", source::program, grows::one_store, "a lock the program takes",
         "the program's own operations", {}, {}},
        // a watched tree's snapshot: the file system's entries, which another user may fill
        {"sgcl::io::detail::WatchSnapshot::nodes", source::input, grows::one_store,
         "WatchSnapshotBudget (32 MiB) of entries and path bytes; past it none is kept (src/io/watch_snapshot.h)",
         "one watch, one snapshot", {&watch_nodes}, {}},
    };
}

PEER_STORES_TABLE(PeerStores_Io, Rows);
