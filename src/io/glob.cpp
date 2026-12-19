//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/io/glob.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/async/coroutine.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/utf8.h>
#include <sgcl/core/vector.h>
#include <sgcl/io/detail/levels.h>
#include <sgcl/io/error.h>
#include <sgcl/io/fs.h>
#include <sgcl/io/glob.h>
#include <sgcl/io/path.h>
#include <src/io/detail/c_text.h>
#include <src/core/detail/text_simd.h>
#include <src/io/element_match.h>
#include <src/io/simulated_disk_state.h>   // sim_disk_here

#include <algorithm>
#include <bit>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace sgcl::inline v1::io {
    expected<glob_pattern, error> glob_pattern::parse(const string& pattern, const glob_options& options) noexcept {
        auto s = detail::glob_compile(pattern, options);
        if (!s) {
            return detail::fail(s);
        }
        return glob_pattern(std::move(*s));
    }
}

namespace sgcl::inline v1::io {
    namespace detail {
        // Whether a part of a pattern has a byte that makes it more than a
        // name (*, ?, [ or a backslash): sixteen bytes a step (a part of 29 bytes 16.8 ->
        // 2.7 ns against libc++ find_first_of; a short one the same).
        // Inline: glob_component asks it of every component a match
        // compares, and as a call it cost io.globmatch 5 %
        SGCL_INLINE_HOT bool glob_has_meta(std::string_view s) noexcept {
            const char* end = s.data() + s.size();
            return sgcl::detail::text_simd::find_first_of(s.data(), end, sgcl::detail::text_simd::small_set('*', '?', '[', '\\')) != end;
        }

        // Whether part i of an alternative has a meta byte: the bit made
        // when it was compiled, the bytes themselves past the 32nd part
        SGCL_INLINE_HOT bool glob_part_meta(const GlobAlternative& a, size_t i) noexcept {
            return i < 32 ? ((a.meta >> i) & 1) != 0 : glob_has_meta(a.parts[i].as_string_view());
        }

        bool glob_component_meta(std::string_view part, bool meta, std::string_view name, bool hidden) noexcept;

        bool glob_form_matches(std::string_view part, const GlobForms& forms, uint32_t f, std::string_view name, bool hidden) noexcept;

        // Part i of the alternative against one component of a name: a part
        // with a wildcard by its compiled form, a literal one as bytes
        SGCL_INLINE_HOT bool glob_part_matches(const GlobAlternative& a, size_t i, std::string_view name, bool hidden) noexcept {
            if (!a.form_of.empty() && a.form_of[i] != UINT32_MAX) {
                // a name shorter than the characters the part needs: no call
                return a.forms->forms[a.form_of[i]].least <= name.size()
                    && glob_form_matches(a.parts[i].as_string_view(), *a.forms, a.form_of[i], name, hidden);
            }
            return a.parts[i].as_string_view() == name;
        }

        size_t glob_class_end(std::string_view s, size_t p) noexcept {
            size_t q = p + 1;
            if (q < s.size() && (s[q] == '!' || s[q] == '^')) {
                ++q;
            }
            bool any = false;
            while (q < s.size()) {
                if (s[q] == ']' && any) {
                    return q;
                }
                if (s[q] == '\\') {
                    ++q;
                }
                ++q;
                any = true;
            }
            return std::string_view::npos;
        }

        void glob_generate(const GlobBraces& t, std::string_view s, std::vector<std::string>& out) {
            static constexpr uint32_t None = UINT32_MAX;
            struct Node {
                uint32_t sequence;
                uint32_t at;
                uint32_t then;
            };
            struct Frame {
                uint32_t after;       // the node after the brace
                uint32_t brace;
                uint32_t next = 0;    // the alternative taken next
                size_t text;
                size_t nodes;
            };
            std::vector<Node> nodes{Node{0, 0, None}};
            std::vector<Frame> frames;
            std::string text;
            uint32_t k = 0;
            for (;;) {
                // forward: the spans written, up to a brace or the end
                uint32_t brace = None;
                while (k != None) {
                    const Node node = nodes[k];
                    const std::vector<GlobItem>& q = t.sequences[node.sequence];
                    uint32_t i = node.at;
                    while (i < q.size() && q[i].brace == None) {
                        text.append(s.substr(q[i].from, q[i].to - q[i].from));
                        ++i;
                    }
                    if (i < q.size()) {
                        brace = q[i].brace;
                        nodes.push_back(Node{node.sequence, i + 1, node.then});
                        break;
                    }
                    k = node.then;
                }
                if (brace == None) {
                    out.emplace_back(text);
                } else {
                    frames.push_back(Frame{uint32_t(nodes.size() - 1), brace, 0, text.size(), nodes.size()});
                }
                // back: the innermost brace with an alternative left takes it
                while (!frames.empty() && frames.back().next == t.braces[frames.back().brace].size()) {
                    frames.pop_back();
                }
                if (frames.empty()) {
                    return;
                }
                Frame& f = frames.back();
                text.resize(f.text);
                nodes.resize(f.nodes);
                nodes.push_back(Node{t.braces[f.brace][f.next++], 0, f.after});
                k = uint32_t(nodes.size() - 1);
            }
        }

        bool glob_expand(std::string_view s, std::vector<std::string>& out) {
            // a pattern whose bytes past those of its braces' syntax (at
            // most three a brace, a brace an alternative more) pass the
            // limit expands past it, whatever it holds
            if (s.size() > GlobMaxExpandedBytes + 3 * GlobMaxAlternatives) {
                return false;
            }
            const uint32_t n = uint32_t(s.size());
            static constexpr uint32_t None = UINT32_MAX;
            GlobBraces t;
            t.sequences.emplace_back();
            GlobCount whole;
            if (s.find('{') == std::string_view::npos) {
                whole = GlobCount{1, n, uint64_t(std::count(s.begin(), s.end(), '/'))};
                if (glob_too_many(whole)) {
                    return false;
                }
                t.sequences[0].push_back(GlobItem{0, n, None});
            } else {
                std::vector<uint32_t> close(n, None);   // a '{' at i: the '}' that closes it
                std::vector<uint32_t> owner(n, None);   // a ',' at j: the '{' at whose level it is
                std::vector<uint8_t> comma(n, 0);       // a '{' that holds a comma at its level
                {
                    std::vector<uint32_t> open;
                    bool classes_close = true;
                    for (uint32_t i = 0; i < n; ++i) {
                        const char c = s[i];
                        if (c == '\\') {
                            ++i;
                        } else if (c == '[') {
                            if (classes_close) {
                                const size_t end = glob_class_end(s, i);
                                if (end != std::string_view::npos) {
                                    i = uint32_t(end);
                                } else {
                                    classes_close = false;
                                }
                            }
                        } else if (c == '{') {
                            open.push_back(i);
                        } else if (c == '}') {
                            if (!open.empty()) {
                                close[open.back()] = i;
                                open.pop_back();
                            }
                        } else if (c == ',' && !open.empty()) {
                            comma[open.back()] = 1;
                            owner[i] = open.back();
                        }
                    }
                }
                // the tree, and the counts of its open braces as it grows
                struct Open {
                    uint32_t at;          // the '{'
                    uint32_t brace;
                    uint32_t sequence;    // the alternative being read
                    GlobCount done;       // the alternatives read
                    GlobCount current;    // the one being read
                };
                std::vector<Open> open;
                uint32_t sequence = 0;
                auto counted = [&]() -> GlobCount& {
                    return open.empty() ? whole : open.back().current;
                };
                auto span = [&](uint32_t from, uint32_t to) {
                    std::vector<GlobItem>& q = t.sequences[sequence];
                    if (!q.empty() && q.back().brace == None && q.back().to == from) {
                        q.back().to = to;
                    } else {
                        q.push_back(GlobItem{from, to, None});
                    }
                    GlobCount& c = counted();
                    c = glob_then(c, GlobCount{1, to - from, uint64_t(std::count(s.data() + from, s.data() + to, '/'))});
                    return !glob_too_many(c);
                };
                bool classes_close = true;
                for (uint32_t i = 0; i < n; ++i) {
                    const char c = s[i];
                    bool fits = true;
                    if (c == '\\') {
                        fits = span(i, i + 2 <= n ? i + 2 : n);
                        ++i;
                    } else if (c == '[' && classes_close) {
                        const size_t end = glob_class_end(s, i);
                        if (end != std::string_view::npos) {
                            fits = span(i, uint32_t(end) + 1);
                            i = uint32_t(end);
                        } else {
                            classes_close = false;
                            fits = span(i, i + 1);
                        }
                    } else if (c == '{' && close[i] != None && comma[i]) {
                        const uint32_t brace = uint32_t(t.braces.size());
                        t.braces.emplace_back();
                        const uint32_t first = uint32_t(t.sequences.size());
                        t.sequences.emplace_back();
                        t.braces[brace].push_back(first);
                        open.push_back(Open{i, brace, first, GlobCount{0, 0, 0}, GlobCount{}});
                        sequence = first;
                    } else if (c == ',' && !open.empty() && owner[i] == open.back().at) {
                        Open& o = open.back();
                        o.done = glob_or(o.done, o.current);
                        o.current = GlobCount{};
                        const uint32_t next = uint32_t(t.sequences.size());
                        t.sequences.emplace_back();
                        t.braces[o.brace].push_back(next);
                        o.sequence = next;
                        sequence = next;
                        fits = !glob_too_many(o.done);
                    } else if (c == '}' && !open.empty() && close[open.back().at] == i) {
                        const Open o = open.back();
                        open.pop_back();
                        sequence = open.empty() ? 0 : open.back().sequence;
                        t.sequences[sequence].push_back(GlobItem{o.at, i + 1, o.brace});
                        GlobCount& c2 = counted();
                        c2 = glob_then(c2, glob_or(o.done, o.current));
                        fits = !glob_too_many(c2);
                    } else {
                        fits = span(i, i + 1);
                    }
                    if (!fits) {
                        return false;
                    }
                }
                if (glob_too_many(whole)) {
                    return false;
                }
            }   // the pairing's tables let go of before the expansion
            out.reserve(out.size() + size_t(whole.count));   // counted above: the vector made once
            glob_generate(t, s, out);
            return true;
        }

        // The spans and the classes a part with a wildcard compiles to: its
        // runs of '*' and its classes (the vectors of GlobForms reserved at
        // their sizes before anything is compiled). The part is well formed
        // (path::detail::valid_pattern, before)
        static void glob_form_count(std::string_view part, size_t& spans, size_t& classes) noexcept {
            for (size_t p = 0; p < part.size();) {
                const char c = part[p];
                if (c == '*') {
                    while (p < part.size() && part[p] == '*') {
                        ++p;
                    }
                    ++spans;
                } else if (c == '[') {
                    p = glob_class_end(part, p) + 1;
                    ++spans;
                    ++classes;
                } else {
                    p += c == '\\' ? 2 : 1;
                }
            }
        }

        // A part with a wildcard compiled (glob_compile): its runs of '*'
        // and its classes as spans by their first byte, each class a set
        // (path::detail::element_class), and the characters a name needs at
        // least. Linear in the part
        static GlobForm glob_form_compile(std::string_view part, GlobForms& fs) {
            GlobForm f;
            f.from = uint32_t(fs.spans.size());
            for (size_t p = 0; p < part.size();) {
                const char c = part[p];
                if (c == '*') {
                    size_t e = p;
                    while (e < part.size() && part[e] == '*') {
                        ++e;
                    }
                    fs.spans.push_back(GlobSpan{uint32_t(p), uint32_t(e), GlobSpan::StarRun});
                    p = e;
                    continue;
                }
                ++f.least;
                if (c == '[') {
                    const size_t end = path::detail::element_class(part, p, fs.classes);
                    fs.spans.push_back(GlobSpan{uint32_t(p), uint32_t(end + 1), uint32_t(fs.classes.classes.size() - 1)});
                    p = end + 1;
                    continue;
                }
                if (c == '\\') {
                    ++p;
                }
                p += p < part.size() ? utf8::decode(part, p).second : 1;
            }
            f.to = uint32_t(fs.spans.size());
            if (f.to > f.from && fs.spans[f.to - 1].cls == GlobSpan::StarRun) {
                const std::string_view tail = part.substr(fs.spans[f.to - 1].end);
                f.literal_tail = std::all_of(tail.begin(), tail.end(), [](char c) { return uint8_t(c) < 0x80 && c != '?' && c != '\\'; });
            }
            return f;
        }

        // A part with a wildcard against one component, by its compiled
        // form: the hidden rule, then a name shorter than the characters the
        // part needs answered at once; then the backtracking to the last
        // '*' (a run of '*' and a class passed in one step through their
        // spans, taken in order, a class tested in its set; at the last '*'
        // of a part ending in ASCII literals, those compared with the name's
        // end), while the steps it goes over again stay within 8 a byte of
        // the name; past that the part's atoms, read from the form
        // (no more of them than twice the name's characters, the shorter
        // names answered above), matched in place
        // (path::detail::element_match_atoms). Either way the work is
        // linear in the name, whatever the length of a class (fix-glob-dos
        // review B1: a class of 65 000 bytes was read to its ']' at each of
        // 32 767 components)
        bool glob_form_matches(std::string_view part, const GlobForms& fs, uint32_t fi, std::string_view name, bool hidden) noexcept {
            if (!glob_visible(part, name, hidden)) {
                return false;
            }
            const GlobForm& f = fs.forms[fi];
            if (f.least > name.size()) {
                return false;
            }
            const GlobSpan* spans = fs.spans.data() + f.from;
            const GlobSpan* spans_end = fs.spans.data() + f.to;
            auto span_at = [&](size_t at) noexcept -> const GlobSpan& {
                return *std::lower_bound(spans, spans_end, at, [](const GlobSpan& s, size_t v) { return s.at < v; });
            };
            constexpr size_t None = std::string_view::npos;
            // the work the backtracking goes over again: at each return to
            // the last '*', the part's bytes gone back over (a forward step
            // moves the part on by a byte at least, and a name's character
            // at least past a '*', whose runs `least` bounds); counted there
            // only, so that a match going forward pays nothing a byte
            const size_t share = 8 * (name.size() + 1) + 64;
            size_t again = 0;
            size_t p = 0, n = 0, star_p = None, star_n = 0;
            const GlobSpan* k = spans;          // the next span: the first at or after p
            const GlobSpan* star_k = spans;     // the one after the last '*'
            bool linear = false;
            while (n < name.size() || p < part.size()) {
                if (p < part.size()) {
                    const char c = part[p];
                    if (c == '*') {
                        star_p = p = k->end;
                        star_k = ++k;
                        star_n = n;
                        if (k == spans_end && f.literal_tail) {
                            // the last '*', ASCII literals after it: those
                            // end the name, the '*' takes what is before
                            // (an ASCII byte never ends a longer sequence,
                            // so the characters stepped over end there too)
                            const size_t tail = part.size() - p;
                            if (name.size() - n < tail) {
                                return false;
                            }
                            const char* t = name.data() + name.size() - tail;
                            for (size_t i = 0; i < tail; ++i) {   // a few bytes: a call to memcmp costs more
                                if (part[p + i] != t[i]) {
                                    return false;
                                }
                            }
                            return true;
                        }
                        continue;
                    }
                    if (n < name.size()) {
                        size_t nl = 0;
                        const uint32_t t = path::detail::element_token(name, n, nl);
                        if (c == '?') {
                            ++p;
                            n += nl;
                            continue;
                        }
                        if (c == '[') {
                            if (fs.classes.contains(k->cls, t)) {
                                p = k->end;
                                ++k;
                                n += nl;
                                continue;
                            }
                        } else {
                            const size_t at = c == '\\' ? p + 1 : p;
                            size_t pl = 0;
                            if (path::detail::element_token(part, at, pl) == t) {
                                p = at + pl;
                                n += nl;
                                continue;
                            }
                        }
                    }
                }
                if (star_p != None && star_n < name.size()) {
                    again += p - star_p + 1;
                    if (again > share) {
                        linear = true;
                        break;
                    }
                    star_n += utf8::decode(name, star_n).second;
                    n = star_n;
                    p = star_p;
                    k = star_k;
                    continue;
                }
                return false;
            }
            if (!linear) {
                return true;
            }
            std::vector<path::detail::ElementAtom> atoms;
            atoms.reserve(2 * f.least + 1);
            for (size_t q = 0; q < part.size();) {
                path::detail::ElementAtom a;
                const char c = part[q];
                if (c == '*' || c == '[') {
                    const GlobSpan& k = span_at(q);
                    a.kind = c == '*' ? path::detail::ElementAtom::Star : path::detail::ElementAtom::Class;
                    a.token = k.cls;
                    q = k.end;
                } else if (c == '?') {
                    a.kind = path::detail::ElementAtom::Any;
                    ++q;
                } else {
                    if (c == '\\') {
                        ++q;
                    }
                    size_t len = 0;
                    a.token = path::detail::element_token(part, q, len);
                    q += len;
                }
                atoms.push_back(a);
            }
            return path::detail::element_match_atoms(atoms, fs.classes, name).value_or(false);
        }

        // Where the run parts[p] to parts[p + run - 1] (no `**` among them)
        // first matches the path's components from `at` on, the components
        // before it visible; npos where it does not, up to `limit`. Each
        // block of literal parts of the run is looked for in the path's
        // bytes: its parts joined by '/', the components from a place on
        // joined alike, Knuth, Morris and Pratt's search an iterator that
        // gives the block's next occurrence at or after a place and never
        // goes back (a part holds no '/' and neither does a component, so
        // a '/' of the block meets one between two components and its
        // inner parts are whole components; an occurrence is the block's
        // when its last byte ends a component and its first part is a whole
        // one too, the same size as the component it begins in). The place
        // moves to the first one where every block occurs at its offset in
        // the run (a block that occurs only later moves it there), and the
        // run's parts with a wildcard are tested there. The work: the path's
        // bytes from `at` to the match read once by each block, a test of
        // each wildcard part at a place at most: linear in the path times
        // the run's wildcard parts, which the compile bounds
        // (GlobMaxRunWildcards). The tries at each place it replaces (fuzz
        // finding timeout-f7b0a6f2: a literal run of 38 119 parts against
        // 100 000 components "a" took 4 x 10^9 comparisons, minutes).
        // `tries` counts the components the blocks read
        static size_t glob_find_run(const GlobAlternative& a, size_t p, size_t run, std::string_view path, const std::vector<GlobName>& names,
                                    size_t at, size_t limit, bool hidden, size_t* tries) noexcept {
            constexpr size_t None = std::string_view::npos;
            const vector<string>& parts = a.parts;
            struct Block {
                size_t offset;        // its first part's place in the run
                size_t parts;
                size_t bytes;         // its parts joined by '/': text[from, from + bytes)
                size_t from;
                size_t first;         // its first part's size
                size_t next = 0;      // the next component it reads
                size_t start = 0;     // where it began reading (a '/' before every component after it)
                size_t state = 0;
                size_t found = None;  // the last occurrence it gave
            };
            std::vector<Block> blocks;
            std::vector<size_t> wild;   // the places of the wildcard parts in the run
            // the blocks' bytes in one buffer: the search goes back in them to
            // any place its table names (5 bytes a byte of the run with the
            // tables, made only for a run whose tries went past their share)
            std::string text;
            for (size_t i = 0; i < run;) {
                if (glob_part_meta(a, p + i)) {
                    wild.push_back(i);
                    ++i;
                    continue;
                }
                size_t e = i;
                while (e < run && !glob_part_meta(a, p + e)) {
                    ++e;
                }
                Block blk{i, e - i, 0, text.size(), parts[p + i].size()};
                for (size_t k = i; k < e; ++k) {
                    if (k > i) {
                        text += '/';
                    }
                    text += parts[p + k].as_string_view();
                }
                blk.bytes = text.size() - blk.from;
                blocks.push_back(blk);
                i = e;
            }
            // border[from + i]: the longest proper prefix of a block's bytes
            // [0, i) that is also their suffix (a block's table has bytes + 1
            // entries: from + its index in `borders`, the blocks in turn)
            std::vector<uint32_t> borders(text.size() + blocks.size(), 0);
            for (size_t b = 0; b < blocks.size(); ++b) {
                const char* s = text.data() + blocks[b].from;
                uint32_t* f = borders.data() + blocks[b].from + b;
                for (size_t i = 1, k = 0; i < blocks[b].bytes; ++i) {
                    while (k > 0 && s[i] != s[k]) {
                        k = f[k];
                    }
                    if (s[i] == s[k]) {
                        ++k;
                    }
                    f[i + 1] = uint32_t(k);
                }
            }
            // the first occurrence of block b at or after the component `place`
            auto next = [&](size_t b, size_t place) noexcept -> size_t {
                Block& blk = blocks[b];
                if (blk.found != None && blk.found >= place) {
                    return blk.found;
                }
                if (blk.next < place) {
                    blk.next = blk.start = place;
                    blk.state = 0;
                }
                const char* s = text.data() + blk.from;
                const uint32_t* f = borders.data() + blk.from + b;
                auto step = [&](char c) noexcept {
                    while (blk.state > 0 && s[blk.state] != c) {
                        blk.state = f[blk.state];
                    }
                    if (s[blk.state] == c) {
                        ++blk.state;
                    }
                };
                while (blk.next < limit) {
                    const size_t k = blk.next++;
                    if (tries) {
                        ++*tries;
                    }
                    if (k > blk.start) {
                        step('/');   // never a block's last byte: its last part is not empty
                    }
                    const char* c = path.data() + names[k].at;
                    const size_t size = names[k].size;
                    for (size_t i = 0; i < size; ++i) {
                        step(c[i]);
                        if (blk.state == blk.bytes) {
                            blk.state = f[blk.state];
                            if (i + 1 == size && names[k + 1 - blk.parts].size == blk.first) {
                                blk.found = k + 1 - blk.parts;
                            }
                        }
                    }
                    if (blk.found != None && blk.found >= place) {
                        return blk.found;
                    }
                }
                return None;
            };
            size_t seen = at;   // the components before it are visible
            for (size_t j = at; j + run <= limit;) {
                while (seen < j) {   // a `**` passes over visible components only
                    if (!glob_visible("", path.substr(names[seen].at, names[seen].size), hidden)) {
                        return None;
                    }
                    ++seen;
                }
                bool moved = false;
                for (size_t b = 0; b < blocks.size(); ++b) {
                    const size_t s = next(b, j + blocks[b].offset);
                    if (s == None) {
                        return None;
                    }
                    if (s != j + blocks[b].offset) {
                        j = s - blocks[b].offset;
                        moved = true;
                        break;
                    }
                }
                if (moved) {
                    continue;
                }
                bool all = true;
                for (size_t i : wild) {
                    if (!glob_part_matches(a, p + i, path.substr(names[j + i].at, names[j + i].size), hidden)) {
                        all = false;
                        break;
                    }
                }
                if (all) {
                    return j;
                }
                ++j;
            }
            return None;
        }

        bool glob_match_stars(const GlobAlternative& a, std::string_view path, const std::vector<GlobName>& names, bool hidden, bool trailing,
                              size_t* tries, const std::vector<uint32_t>* hidden_names) noexcept {
            auto name = [&](size_t k) noexcept {
                return path.substr(names[k].at, names[k].size);
            };
            auto star = [](const string& part) noexcept {
                return part.as_string_view() == "**";
            };
            const vector<string>& parts = a.parts;
            const size_t count = parts.size();
            const size_t total = names.size();
            // the parts before the first `**`, from the path's first component
            size_t head = 0;
            while (head < count && !star(parts[head])) {
                ++head;
            }
            // the parts after the last `**`, up to the path's last component
            size_t tail_at = count;
            while (tail_at > head && !star(parts[tail_at - 1])) {
                --tail_at;
            }
            const size_t tail = count - tail_at;
            if (head + tail > total) {
                return false;
            }
            const size_t limit = total - tail;
            for (size_t i = 0; i < head; ++i) {
                if (!glob_part_matches(a, i, name(i), hidden)) {
                    return false;
                }
            }
            for (size_t i = 0; i < tail; ++i) {
                if (!glob_part_matches(a, tail_at + i, name(limit + i), hidden)) {
                    return false;
                }
            }
            // each run of parts between two `**`, where it first begins after
            // the run before: a `**` passes over visible components only
            size_t at = head;
            for (size_t p = head + 1; p + 1 < tail_at;) {
                if (star(parts[p])) {
                    ++p;
                    continue;
                }
                size_t end = p;
                while (!star(parts[end])) {
                    ++end;
                }
                const size_t run = end - p;
                // tried at each place in turn, its parts compared until one
                // fails: as many tests as places for the runs of patterns
                // as they are written. A run whose tries compare more than
                // GlobRunTestsAPlace parts a place (a long run, its first
                // parts met again and again) is searched from the next place
                // on by its blocks of literal parts (glob_find_run), linear
                // in the path's bytes times its wildcard parts
                bool found = false;
                size_t tests = 0;
                for (size_t j = at; j + run <= limit; ++j) {
                    if (tries) {
                        ++*tries;
                    }
                    size_t i = 0;
                    while (i < run && glob_part_matches(a, p + i, name(j + i), hidden)) {
                        ++i;
                    }
                    if (i == run) {
                        at = j + run;
                        found = true;
                        break;
                    }
                    if (!glob_visible("", name(j), hidden)) {
                        break;
                    }
                    tests += i + 1;
                    if (tests > GlobRunTestsAPlace * (j + 1 - at + run)) {
                        const size_t next = glob_find_run(a, p, run, path, names, j + 1, limit, hidden, tries);
                        found = next != std::string_view::npos;
                        at = found ? next + run : at;
                        break;
                    }
                }
                if (!found) {
                    return false;
                }
                p = end;
            }
            // the last `**`: the components left before the tail, visible,
            // and one at least where it ends the pattern of a path without
            // a trailing "/"
            if (tail == 0 && !trailing && at == limit) {
                return false;
            }
            if (hidden_names) {   // the path's hidden components, found once for all the alternatives
                auto h = std::lower_bound(hidden_names->begin(), hidden_names->end(), uint32_t(at));
                return h == hidden_names->end() || *h >= limit;
            }
            for (size_t k = at; k < limit; ++k) {
                if (!glob_visible("", name(k), hidden)) {
                    return false;
                }
            }
            return true;
        }

        bool glob_match_plain(const GlobAlternative& a, std::string_view path, size_t at, bool hidden) noexcept {
            size_t p = 0;
            while (at < path.size()) {
                size_t end = path.find('/', at);
                if (end == std::string_view::npos) {
                    end = path.size();
                }
                if (end > at) {
                    if (p == a.parts.size() || !glob_part_matches(a, p, path.substr(at, end - at), hidden)) {
                        return false;
                    }
                    ++p;
                }
                at = end + 1;
            }
            return p == a.parts.size();
        }

        bool glob_match(const GlobState& s, std::string_view path) noexcept {
            if (path.size() > path::detail::MaxMatchSubject) {
                return false;   // not a path: nothing of it read (DESIGN 603)
            }
            const bool rooted = !path.empty() && path[0] == '/';
            const bool trailing = path.size() > 1 && path.back() == '/';
            const size_t start = rooted ? 1 : 0;
            std::vector<GlobName> names;   // split once, for the alternatives with `**`
            std::vector<uint32_t> hidden_names;   // the places of those a `**` may not pass over, in order
            bool split = false;
            for (const GlobAlternative& a : s.alternatives) {
                // a path written as a directory ("a/b/") is matched by a
                // pattern ending in "/" or in `**`, and only by those
                // (Python's translate); one ending in "/" asks for it
                if (a.rooted != rooted || (a.dir_only && !trailing)
                    || (trailing && !a.dir_only && (a.parts.empty() || a.parts.back().as_string_view() != "**"))) {
                    continue;
                }
                if (!a.star) {
                    if (glob_match_plain(a, path, start, s.hidden)) {
                        return true;
                    }
                    continue;
                }
                if (!split) {   // once: a path of no component ("////") is not read again for each alternative
                    split = true;
                    for (size_t at = start; at < path.size();) {
                        size_t end = path.find('/', at);
                        if (end == std::string_view::npos) {
                            end = path.size();
                        }
                        if (end > at) {
                            if (!glob_visible("", path.substr(at, end - at), s.hidden)) {
                                hidden_names.push_back(uint32_t(names.size()));
                            }
                            names.push_back(GlobName{uint32_t(at), uint32_t(end - at)});
                        }
                        at = end + 1;
                    }
                }
                if (glob_match_stars(a, path, names, s.hidden, trailing, nullptr, &hidden_names)) {
                    return true;
                }
            }
            return false;
        }

        // The parts with a wildcard compiled once, after the alternatives are
        // made: a form a part string (the alternatives share theirs, the
        // string's data the key: the occurrences sorted by it, 16 bytes each
        // while compiled, no table of nodes), the vectors of GlobForms made at
        // their sizes, each alternative with a wildcard given its parts'
        // forms (4 bytes a part) and the one GlobForms
        static void glob_compile_forms(GlobState& s) {
            struct Occurrence {
                const char* data;
                uint32_t alternative;
                uint32_t part;
            };
            std::vector<Occurrence> occurrences;
            size_t count = 0;
            for (const GlobAlternative& a : s.alternatives) {
                for (size_t i = 0; i < a.parts.size(); ++i) {
                    count += glob_part_meta(a, i);
                }
            }
            if (count == 0) {
                return;
            }
            occurrences.reserve(count);
            for (size_t k = 0; k < s.alternatives.size(); ++k) {
                GlobAlternative& a = s.alternatives[k];
                bool any = false;
                for (size_t i = 0; i < a.parts.size(); ++i) {
                    if (glob_part_meta(a, i)) {
                        occurrences.push_back(Occurrence{a.parts[i].data(), uint32_t(k), uint32_t(i)});
                        any = true;
                    }
                }
                if (any) {
                    a.form_of.assign(a.parts.size(), UINT32_MAX);
                }
            }
            std::sort(occurrences.begin(), occurrences.end(), [](const Occurrence& x, const Occurrence& y) { return x.data < y.data; });
            tracked_ptr<GlobForms> forms = make_tracked<GlobForms>();
            size_t forms_count = 0, spans = 0, classes = 0;
            for (size_t i = 0; i < occurrences.size(); ++i) {
                if (i == 0 || occurrences[i].data != occurrences[i - 1].data) {
                    ++forms_count;
                    glob_form_count(s.alternatives[occurrences[i].alternative].parts[occurrences[i].part].as_string_view(), spans, classes);
                }
            }
            forms->forms.reserve(forms_count);
            forms->spans.reserve(spans);
            forms->classes.classes.reserve(classes);
            for (size_t i = 0; i < occurrences.size(); ++i) {
                const Occurrence& o = occurrences[i];
                GlobAlternative& a = s.alternatives[o.alternative];
                if (i == 0 || o.data != occurrences[i - 1].data) {
                    forms->forms.push_back(glob_form_compile(a.parts[o.part].as_string_view(), *forms));
                }
                a.form_of[o.part] = uint32_t(forms->forms.size() - 1);
                a.forms = forms;
            }
        }

        expected<tracked_ptr<GlobState>, error> glob_compile(const string& text, const glob_options& options) {
            std::vector<std::string> expanded;
            if (!glob_expand(text.as_string_view(), expanded)) {
                return detail::fail(error(errc::invalid_pattern, "glob", text));
            }
            tracked_ptr<GlobState> s = make_tracked<GlobState>();
            s->text = text;
            s->hidden = options.hidden;
            s->literal = expanded.size() == 1;
            // The memory follows the expansion (glob-bound, the fuzz row
            // io/glob of tests/fuzz/memory_bounds.txt): every vector made
            // once at its size (a vector grown a buffer after another
            // leaves the old ones to the next collection; an alternative's
            // components, its runs of bytes other than '/', are counted
            // before its vector is made), and a component already made in
            // this compile is that string, not a new one: the previous
            // alternative's at its place (from the start or the end: braces
            // change a few components and keep the rest), any one of a
            // single character (a table of 256), any other one last made in
            // its slot of a table of up to 4096. A component is then a word
            // of 8 bytes and, when new, a string of 12 bytes or more for at
            // least 3 bytes of the expansion (one character is never new
            // twice): at most (8 + 12) / 3 = 6.7 bytes a byte (612
            // alternatives of 33 components, the finding's, were 20 196
            // strings, now 50; "a/" x 200 000 was 200 000, now 1).
            // The table of the longer ones is a cache, not a search: a slot
            // holds the last component made there, and a miss (a collision
            // too) only makes a string, as without the table, so its index
            // needs no keyed hash (no chain to lengthen: no HashDoS); its key,
            // the first two bytes, the last two and the length, is the
            // whole of a component up to 4 bytes and decides most misses
            // without reading the string
            s->alternatives.reserve(expanded.size());
            size_t most = 0;   // components at most: a component and its '/' are 2 bytes
            for (const std::string& one : expanded) {
                most += one.size() / 2 + 1;
            }
            struct Made {
                const string* part = nullptr;   // into a parts' buffer, made once at its size
                uint64_t key = 0;
            };
            constexpr size_t Singles = 256;
            // the tables only past a few components (a short pattern's
            // strings are within the row's slack; its compile makes none)
            const size_t slots = most > 32 ? std::min<size_t>(4096, std::bit_ceil(most)) : 0;
            const int shift = slots ? 64 - std::countr_zero(slots) : 0;
            std::vector<Made> made(slots ? Singles + slots : 0);
            const GlobAlternative* previous = nullptr;
            size_t all_run_wild = 0;   // the wildcard parts of the runs between two `**`, in all the alternatives
            for (const std::string& one : expanded) {
                bool after_star = false;   // a `**` before the run being read
                size_t run_wild = 0;       // its parts with a wildcard
                GlobAlternative a;
                std::string_view v(one);
                a.rooted = !v.empty() && v[0] == '/';
                a.dir_only = v.size() > 1 && v.back() == '/';
                const size_t first = a.rooted ? 1 : 0;
                size_t count = 0;
                for (size_t i = first; i < v.size(); ++i) {
                    count += v[i] != '/' && (i == first || v[i - 1] == '/');
                }
                if (count == 0 && !a.rooted) {
                    continue;   // an empty alternative names nothing
                }
                a.parts.reserve(count);
                for (size_t at = first; at < v.size();) {
                    size_t end = v.find('/', at);
                    if (end == std::string_view::npos) {
                        end = v.size();
                    }
                    if (end > at) {
                        const std::string_view part = v.substr(at, end - at);
                        if (!path::detail::valid_pattern(part)) {
                            return detail::fail(error(errc::invalid_pattern, "glob", text));
                        }
                        const bool meta = glob_has_meta(part);
                        s->literal = s->literal && !meta;
                        a.star = a.star || part == "**";
                        if (part == "**") {
                            // a run between two `**` is searched with a test of
                            // each wildcard part at a place (glob_find_run)
                            if (after_star) {
                                all_run_wild += run_wild;
                                if (run_wild > GlobMaxRunWildcards || all_run_wild > GlobMaxRunWildcardsTotal) {
                                    return detail::fail(error(errc::invalid_pattern, "glob", text));
                                }
                            }
                            after_star = true;
                            run_wild = 0;
                        } else {
                            run_wild += meta;
                        }
                        const size_t i = a.parts.size();
                        if (meta && i < 32) {
                            a.meta |= uint32_t(1) << i;
                        }
                        const vector<string>* p = previous ? &previous->parts : nullptr;
                        if (p && i < p->size() && (*p)[i].as_string_view() == part) {
                            a.parts.push_back((*p)[i]);
                        } else if (p && count - i <= p->size() && (*p)[p->size() - (count - i)].as_string_view() == part) {
                            a.parts.push_back((*p)[p->size() - (count - i)]);
                        } else if (!slots) {
                            a.parts.push_back(string(part));
                        } else if (part.size() == 1) {
                            Made& m = made[(unsigned char)part[0]];   // the character is the slot: no comparison
                            if (m.part) {
                                a.parts.push_back(*m.part);
                            } else {
                                a.parts.push_back(string(part));
                                m.part = &a.parts.back();
                            }
                        } else {
                            const unsigned char* b = reinterpret_cast<const unsigned char*>(part.data());
                            const size_t n = part.size();
                            const uint64_t key = uint64_t(b[0]) | uint64_t(b[1]) << 8 | uint64_t(b[n - 2]) << 16 | uint64_t(b[n - 1]) << 24 | uint64_t(n) << 32;
                            Made& m = made[Singles + size_t((key * 0x9E3779B97F4A7C15ull) >> shift)];
                            if (m.part && m.key == key && (n <= 4 || m.part->as_string_view() == part)) {
                                a.parts.push_back(*m.part);
                            } else {
                                a.parts.push_back(string(part));
                                m = Made{&a.parts.back(), key};
                            }
                        }
                    }
                    at = end + 1;
                }
                s->alternatives.push_back(std::move(a));
                previous = &s->alternatives.back();
            }
            glob_compile_forms(*s);
            return s;
        }

        // The walk's look at the disk: the system's, or the simulated disk
        // in use (DESIGN 997: a listing through the path io::read_dir
        // takes, a type through io::stat and io::lstat, so a disk in use
        // sees the walk whole, never half of it on the real one). One load
        // of the disk's flag a directory listed or a path looked at
        template<class F>
        int glob_list(const std::string& dir, F&& f) {
            if (sim_disk_here()) [[unlikely]] {
                vector<directory_entry> entries;
                if (auto r = _read_dir_into(dir.empty() ? std::string_view(".") : std::string_view(dir), entries, false); !r) {
                    const int e = r.error().code().value();
                    return e ? e : EIO;
                }
                for (const directory_entry& e : entries) {
                    f(e.name.as_string_view(), e.type == file_type::directory ? GlobType::directory : e.type == file_type::symlink ? GlobType::link : GlobType::other);
                }
                return 0;
            }
            return glob_each(dir, std::forward<F>(f));
        }

        // The path's type (stat, or lstat when `follow` is false): 0 and
        // the type, or the errno of the refusal
        int glob_type(const std::string& path, bool follow, GlobType& t) {
            if (sim_disk_here()) [[unlikely]] {
                auto i = follow ? io::stat(path) : io::lstat(path);
                if (!i) {
                    const int e = i.error().code().value();
                    return e ? e : EIO;
                }
                t = i->is_directory() ? GlobType::directory : i->type == file_type::symlink ? GlobType::link : GlobType::other;
                return 0;
            }
            struct ::stat st;
            if ((follow ? ::stat(path.c_str(), &st) : ::lstat(path.c_str(), &st)) != 0) {
                return errno;
            }
            t = S_ISDIR(st.st_mode) ? GlobType::directory : S_ISLNK(st.st_mode) ? GlobType::link : GlobType::other;
            return 0;
        }

        void GlobWalk::run() {
            std::vector<GlobNext> pending;
            Levels<GlobLevel> levels;
            _step(_a.rooted ? std::string("/") : std::string(), 0, pending, levels);
            std::string dir;
            while (!levels.empty() && _too_long.empty()) {
                GlobLevel& level = levels.top();
                if (level.next == level.end) {
                    levels.pop();
                    pending.resize(levels.empty() ? 0 : levels.top().end);
                    continue;
                }
                const size_t p = level.p;
                GlobNext& next = pending[level.next++];
                if (next.check && !_is_dir(next.path, next.type)) {
                    continue;
                }
                dir = std::move(next.path);   // taken: the run is cut off before its place is used again
                _step(dir, p, pending, levels);
            }
        }

        auto GlobWalk::_join(const std::string& dir, std::string_view name) -> std::string {
            std::string p;
            p.reserve(dir.size() + 1 + name.size());
            p = dir;
            if (!p.empty() && p.back() != '/') {
                p += '/';
            }
            p.append(name);
            return p;
        }

        bool GlobWalk::_is_dir(const std::string& path, GlobType t) {
            if (t == GlobType::directory) {
                return true;
            }
            if (t == GlobType::link || t == GlobType::unknown) {
                GlobType found = GlobType::other;
                if (const int e = glob_type(path, true, found); e == 0) {
                    return found == GlobType::directory;
                } else {
                    _refused(path, e);
                }
            }
            return false;
        }

        bool GlobWalk::_is_real_dir(const std::string& path, GlobType t) {
            if (t == GlobType::unknown) {
                GlobType found = GlobType::other;
                if (const int e = glob_type(path, false, found); e == 0) {
                    return found == GlobType::directory;
                } else {
                    _refused(path, e);
                }
                return false;
            }
            return t == GlobType::directory;
        }

        void GlobWalk::_refused(const std::string& path, int e) {
            if (e == ENAMETOOLONG && _too_long.empty() && path::detail::there_by_elements(path)) {
                _too_long = path.empty() ? std::string(".") : path;
            }
        }

        void GlobWalk::_yield(std::string path, bool is_dir) {
            if (_a.dir_only) {
                if (is_dir) {
                    if (path.back() != '/') {
                        path += '/';
                    }
                    _out.push_back(std::move(path));
                }
            } else {
                _out.push_back(std::move(path));
            }
        }

        void GlobWalk::_descendants(const std::string& dir, std::vector<std::pair<std::string, bool>>& found, bool files) {
            std::vector<size_t> subdirectories;   // their places in `found`, the runs of the directories being listed
            Levels<WalkLevel> levels;
            auto list = [&](const std::string& at) {
                const size_t begin = subdirectories.size();
                const int opened = glob_list(at, [&](std::string_view name, GlobType t) {
                    if (!glob_visible("", name, _hidden)) {
                        return;
                    }
                    std::string path = _join(at, name);
                    const bool real = _is_real_dir(path, t);
                    if (real) {
                        subdirectories.push_back(found.size());
                        found.push_back({std::move(path), true});
                    } else if (files) {
                        const bool is_dir = _a.dir_only && _is_dir(path, t);
                        found.push_back({std::move(path), is_dir});
                    }
                });
                _refused(at, opened);
                if (subdirectories.size() > begin) {
                    levels.push(WalkLevel{begin, subdirectories.size()});
                }
            };
            list(dir);
            while (!levels.empty() && _too_long.empty()) {
                WalkLevel& level = levels.top();
                if (level.next == level.end) {
                    levels.pop();
                    subdirectories.resize(levels.empty() ? 0 : levels.top().end);
                    continue;
                }
                const std::string path = found[subdirectories[level.next++]].first;   // a copy: the listing below adds to found
                list(path);
            }
        }

        void GlobWalk::_step(const std::string& dir, size_t p, std::vector<GlobNext>& pending, Levels<GlobLevel>& levels) {
            const size_t begin = pending.size();
            _one_step(dir, p, pending);
            if (pending.size() > begin) {
                levels.push(GlobLevel{begin, pending.size(), p + 1});
            }
        }

        void GlobWalk::_one_step(const std::string& dir, size_t p, std::vector<GlobNext>& pending) {
            if (p == _a.parts.size()) {   // a rooted pattern of no component: "/"
                _out.push_back(dir);
                return;
            }
            const bool last = p + 1 == _a.parts.size();
            std::string_view part = _a.parts[p].as_string_view();
            if (part == "**") {
                std::vector<std::pair<std::string, bool>> under;
                _descendants(dir, under, last && !_a.dir_only);
                if (!_too_long.empty()) {
                    return;
                }
                if (last) {
                    if (!dir.empty() && io::is_directory(dir)) {
                        _out.push_back(dir.back() == '/' ? dir : dir + '/');   // the empty match: the directory itself, with its slash
                    }
                    for (auto& [path, is_dir] : under) {
                        _yield(std::move(path), is_dir);
                    }
                    return;
                }
                pending.push_back(GlobNext{dir, GlobType::directory, false});
                for (auto& [path, is_dir] : under) {
                    if (is_dir) {
                        pending.push_back(GlobNext{std::move(path), GlobType::directory, false});
                    }
                }
                return;
            }
            const bool meta = glob_part_meta(_a, p);
            if (!meta) {
                std::string path = _join(dir, part);
                if (!last) {
                    pending.push_back(GlobNext{std::move(path), GlobType::directory, false});
                    return;
                }
                GlobType found = GlobType::other;
                if (const int e = glob_type(path, false, found); e != 0) {
                    _refused(path, e);
                    return;
                }
                const bool is_dir = found == GlobType::directory || (found == GlobType::link && io::is_directory(path));
                _yield(std::move(path), is_dir);
                return;
            }
            const int opened = glob_list(dir, [&](std::string_view name, GlobType t) {
                if (!glob_part_matches(_a, p, name, _hidden)) {
                    return;
                }
                if (last) {
                    std::string path = _join(dir, name);
                    const bool is_dir = _a.dir_only && _is_dir(path, t);
                    _yield(std::move(path), is_dir);
                } else if (t != GlobType::other) {
                    pending.push_back(GlobNext{_join(dir, name), t, true});   // walked into after the listing is closed
                }
            });
            _refused(dir, opened);
        }

        expected<vector<string>, error> glob_walk(const GlobState& s) {
            std::vector<std::string> found;
            for (const GlobAlternative& a : s.alternatives) {
                GlobWalk walk(a, s.hidden, found);
                walk.run();
                if (!walk.too_long().empty()) {
                    return detail::fail(error(error_code(ENAMETOOLONG, std::system_category()), "glob", string(walk.too_long())));
                }
            }
            std::sort(found.begin(), found.end());
            found.erase(std::unique(found.begin(), found.end()), found.end());
            vector<string> out;
            out.reserve(found.size());
            for (auto& f : found) {
                out.push_back(string(f));
            }
            return out;
        }
    }

    expected<vector<string>, error> glob(string_view pattern, const glob_options& options) noexcept {
        if (io::detail::nul_inside(pattern)) [[unlikely]] {   // the system would end it at the NUL (DESIGN 997)
            return io::detail::nul_refused("glob", pattern);
        }
        auto s = detail::glob_compile(string(pattern), options);
        if (!s) {
            return detail::fail(s);
        }
        return detail::glob_walk(**s);
    }

    expected<vector<string>, error> glob(const glob_pattern& pattern) noexcept {
        const detail::GlobState& s = detail::GlobAccess::state(pattern);
        if (io::detail::nul_inside(s.text.as_string_view())) [[unlikely]] {   // a compiled pattern keeps a NUL (parse takes one): the walk's stat and opendir would end the path at it; the answer of (1) (DESIGN 1512)
            return io::detail::nul_refused("glob", s.text.as_string_view());
        }
        return detail::glob_walk(s);
    }
}

namespace sgcl::inline v1::io {
    namespace detail {
        uint64_t glob_add(uint64_t a, uint64_t b) noexcept {
            const uint64_t s = a + b;
            return s > GlobSaturated ? GlobSaturated : s;
        }

        uint64_t glob_mul(uint64_t a, uint64_t b) noexcept {
            uint64_t p;
            return __builtin_mul_overflow(a, b, &p) || p > GlobSaturated ? GlobSaturated : p;
        }

        bool glob_visible(std::string_view part, std::string_view name, bool hidden) noexcept {
            if (name.empty() || name[0] != '.') {
                return true;
            }
            if (name == "." || name == "..") {
                return false;
            }
            return hidden || (!part.empty() && part[0] == '.');
        }

        bool glob_component(std::string_view part, std::string_view name, bool hidden) noexcept {
            return glob_component_meta(part, glob_has_meta(part), name, hidden);
        }

        bool glob_component_meta(std::string_view part, bool meta, std::string_view name, bool hidden) noexcept {
            if (!meta) {
                return part == name;
            }
            return glob_visible(part, name, hidden) && path::detail::match_element(part, name).value_or(false);
        }
    }
}

namespace sgcl::inline v1::io {
    async::task<expected<vector<string>, error>> async_glob(const string& pattern, const glob_options& options) noexcept {
        return detail::on_pool([pattern, options] { return glob(pattern, options); });
    }
}
