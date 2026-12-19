//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// txt::regex over a pattern and a text from outside. The first byte picks
// where a search starts; the pattern and the text are split at a NUL.
// std::regex is no oracle — it backtracks, takes what this refuses and
// parts from it on the empty loop by design — so what is held is mostly
// what the engine says about itself, which must agree whichever road asks:
//   - compile answers a regex or an error with a message and a place in
//     the pattern, and never anything else; the regex's pattern is the
//     source and its group count is every match's;
//   - contains is find has a value is count above nought is all() not
//     empty, and full_match is \A(?:pattern)\z found;
//   - all() is find() asked again from where the last match left it (a
//     match of no width a code point on), the matches in order and never
//     overlapping, the first of them find's, the groups inside the match,
//     and the positions, over UTF-8, on the starts of code points;
//   - find from a place finds nothing before it;
//   - replace with "$0" gives the text back, with "" what the pieces of
//     split are put together, and split gives count + 1 pieces, a limit
//     no more than it says;
//   - the time is the engine's promise, linear in the text times the
//     program: libFuzzer's -timeout stops an input that is not, and the
//     text is held to a budget against the program's size so that a
//     linear one never comes near it;
//   - the compiler's walks over the tree, on explicit stacks since package
//     1212, write what the descent of calls they replaced wrote (kept
//     below as it was): the same instructions, anchor and required run,
//     the same steps counted, and the same fault at the same count under a
//     small budget of instructions or steps.
// With SGCL_FUZZ_PCRE2 defined (and PCRE2 given to the compiler), PCRE2 is
// the oracle on the first match and its groups, over the patterns both
// engines read alike: ASCII letters and digits, any other code point, '.',
// classes without escapes, groups that capture and (?:), alternation,
// anchors, and the quantifiers on a single atom only — a quantified group
// is where the two part by design (the empty turn of a loop: regex.md).
// The text is searched in a buffer of exactly its size (tests/fuzz/input.h),
// where ASan sees a read past it; a match and the pieces of split with
// bytes hold their text, that buffer with its owner (found_of, split
// below), and their places are counted from it; an empty piece of split
// holds nothing.
// Built with libFuzzer:
//   tests/fuzz/run.sh tests/txt/fuzz/regex_fuzz.cpp 300
// and with the oracle:
//   SGCL_FUZZ_LIBS="-DSGCL_FUZZ_PCRE2 -I/opt/homebrew/opt/pcre2/include -L/opt/homebrew/opt/pcre2/lib -lpcre2-8" \
//       tests/fuzz/run.sh tests/txt/fuzz/regex_fuzz.cpp 300
#include <sgcl/txt/txt.h>
#include <tests/fuzz/input.h>

#ifdef SGCL_FUZZ_PCRE2
#define PCRE2_CODE_UNIT_WIDTH 8
#include <pcre2.h>
#endif

#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>
#include <vector>

namespace {
    using namespace sgcl;

    void check(bool ok) {
        if (!ok) {
            __builtin_trap();
        }
    }

    struct Found {
        size_t begin;
        size_t end;
        std::vector<std::pair<size_t, size_t>> groups;   // npos for a group that took no part
    };

    constexpr size_t None = size_t(-1);

    // A match holds its text (match::subject()): the text given, as it is,
    // when that has an owner, and otherwise a copy of it made for the match
    // (docs/sgcl/txt/README.md, "The rules" 2: a form whose answer keeps
    // pieces of the text "holds a slice with an owner as it is, any other
    // text copied once into an object of its size"; regex::find). The
    // match and its groups are pieces of the subject, so their places are
    // counted from it, never from the harness's buffer (fix-txt-fuzz,
    // DESIGN 758: until then a group's place was counted from the buffer,
    // which every text without an owner tripped)
    Found found_of(const txt::match& m, const string_slice& text) {
        const string_slice& subject = m.subject();
        check(subject.size() == text.size());
        check(text.empty() || bool(subject.owner()));
        Found f{m.begin_at(), m.end_at(), {}};
        check(f.begin <= f.end && f.end <= subject.size());
        check(m.text().data() == subject.data() + f.begin && m.text().size() == f.end - f.begin);
        for (size_t g = 1; g <= m.group_count(); ++g) {
            auto piece = m.group(g);
            if (!piece) {
                f.groups.push_back({None, None});
            } else {
                check(piece->data() >= subject.data() && piece->data() + piece->size() <= subject.data() + subject.size());
                size_t at = size_t(piece->data() - subject.data());
                f.groups.push_back({at, at + piece->size()});
            }
        }
        return f;
    }

    bool same(const Found& a, const Found& b) {
        return a.begin == b.begin && a.end == b.end && a.groups == b.groups;
    }

    bool starts_code_point(std::string_view text, size_t at) {
        return at >= text.size() || (uint8_t(text[at]) & 0xC0) != 0x80;
    }

    // What one match must be, wherever it came from
    void well_formed(const Found& f, const txt::regex& re, std::string_view text, bool utf8) {
        check(f.begin <= f.end && f.end <= text.size());
        check(f.groups.size() == re.group_count());
        for (auto [from, to] : f.groups) {
            if (from == None) {
                check(to == None);
                continue;
            }
            check(f.begin <= from && from <= to && to <= f.end);
            if (utf8) {
                check(starts_code_point(text, from) && starts_code_point(text, to));
            }
        }
        if (utf8) {
            check(starts_code_point(text, f.begin) && starts_code_point(text, f.end));
        }
    }

    size_t one_point(std::string_view text, size_t at) {
        return at < text.size() ? utf8::decode(text, at).second : 1;
    }

#ifdef SGCL_FUZZ_PCRE2
    // Whether PCRE2 reads the pattern as this engine does (above)
    bool both_read_alike(std::string_view p) {
        if (!utf8::valid(p)) {
            return false;
        }
        bool atom = false;         // whether a quantifier may follow
        bool quantified = false;   // whether one just did, which only '?' (lazy) may follow
        bool lazy = false;
        for (size_t i = 0; i < p.size(); ++i) {
            char c = p[i];
            if (c == '*' || c == '+' || c == '?' || c == '{') {
                if (c == '?' && quantified && !lazy) {
                    lazy = true;
                    continue;
                }
                if (!atom || quantified) {
                    return false;
                }
                if (c == '{') {
                    size_t k = i + 1;
                    size_t digits = 0;
                    while (k < p.size() && p[k] >= '0' && p[k] <= '9') {
                        ++k, ++digits;
                    }
                    if (!digits || k >= p.size()) {
                        return false;
                    }
                    if (p[k] == ',') {
                        ++k;
                        while (k < p.size() && p[k] >= '0' && p[k] <= '9') {
                            ++k;
                        }
                    }
                    if (k >= p.size() || p[k] != '}') {
                        return false;
                    }
                    i = k;
                }
                quantified = true;
                lazy = false;
                continue;
            }
            quantified = false;
            lazy = false;
            if (c == '\\' || c == '}' || c == ']') {
                return false;
            }
            if (c == '(') {
                if (i + 1 < p.size() && p[i + 1] == '?') {
                    if (i + 2 >= p.size() || p[i + 2] != ':') {
                        return false;
                    }
                    i += 2;
                }
                atom = false;
            } else if (c == ')') {
                atom = false;   // a quantified group: where the two part by design
            } else if (c == '|' || c == '^' || c == '$') {
                atom = false;
            } else if (c == '[') {
                size_t k = i + 1;
                if (k < p.size() && p[k] == '^') {
                    ++k;
                }
                if (k >= p.size() || p[k] == ']') {
                    return false;
                }
                while (k < p.size() && p[k] != ']') {
                    if (p[k] == '[' || p[k] == '\\') {
                        return false;
                    }
                    ++k;
                }
                if (k >= p.size()) {
                    return false;
                }
                i = k;
                atom = true;
            } else {
                atom = true;   // a letter, a digit, '.', any other code point
            }
        }
        return true;
    }

    void against_pcre2(const txt::regex& re, std::string_view p, const string_slice& text) {
        if (!both_read_alike(p) || !utf8::valid(std::string_view(text.data(), text.size()))) {
            return;
        }
        pcre2_compile_context* cc = pcre2_compile_context_create(nullptr);
        pcre2_set_newline(cc, PCRE2_NEWLINE_LF);
        int error = 0;
        PCRE2_SIZE at = 0;
        pcre2_code* code = pcre2_compile(reinterpret_cast<PCRE2_SPTR>(p.data()), p.size(),
                                         PCRE2_UTF | PCRE2_DOLLAR_ENDONLY, &error, &at, cc);
        pcre2_compile_context_free(cc);
        if (!code) {
            return;   // what PCRE2 refuses (a count past its own bounds) is nothing to compare
        }
        uint32_t groups = 0;
        pcre2_pattern_info(code, PCRE2_INFO_CAPTURECOUNT, &groups);
        check(groups == re.group_count());
        pcre2_match_data* md = pcre2_match_data_create_from_pattern(code, nullptr);
        int rc = pcre2_match(code, reinterpret_cast<PCRE2_SPTR>(text.data()), text.size(), 0, 0, md, nullptr);
        auto ours = re.find(text);
        if (rc == PCRE2_ERROR_NOMATCH) {
            check(!ours);
        } else if (rc > 0) {
            check(ours.has_value());
            PCRE2_SIZE* ov = pcre2_get_ovector_pointer(md);
            Found theirs{size_t(ov[0]), size_t(ov[1]), {}};
            for (uint32_t g = 1; g <= groups; ++g) {
                bool unset = g >= uint32_t(rc) || ov[2 * g] == PCRE2_UNSET;
                theirs.groups.push_back(unset ? std::pair{None, None} : std::pair{size_t(ov[2 * g]), size_t(ov[2 * g + 1])});
            }
            check(same(found_of(*ours, text), theirs));
        }
        pcre2_match_data_free(md);
        pcre2_code_free(code);
    }
#endif

    void matching(const txt::regex& re, std::string_view p, const string_slice& text, size_t from) {
        std::string_view view(text.data(), text.size());
        bool utf8 = utf8::valid(view);
        check(re.pattern().as_string_view() == p);

        auto first = re.find(text);
        bool contains = re.contains(text);
        size_t count = re.count(text);
        check(contains == first.has_value());
        check(contains == (count > 0));
        check(re.all(text).empty() == !contains);

        // all() is find() asked again from where the last match left it
        // (each match checked as it comes and only the first kept: a pattern
        // that matches at every place of a text of 1 MB makes a match a
        // byte). A match holds a copy of a text without an owner (found_of),
        // so the matches asked one by one are asked over one managed string
        // of the text, which they hold as it is: asked over the buffer, a
        // pattern matching at every byte copied the text a match (memory
        // mode: 17.5 MB managed from 4096 bytes, "\xa0|" over 4093 bytes)
        string copy(view);
        string_slice owned(copy);
        size_t seen = 0;
        size_t next = 0;
        for (const auto& m : re.all(text)) {
            Found f = found_of(m, text);
            well_formed(f, re, view, utf8);
            check(f.begin >= next);
            auto again = re.find(owned, next);
            check(again.has_value() && same(found_of(*again, owned), f));
            check(view.empty() || again->subject().data() == owned.data());   // an empty text has no object to hold
            next = f.end + (f.begin == f.end ? one_point(view, f.end) : 0);
            if (seen++ == 0 && first) {
                check(same(found_of(*first, text), f));
            }
            check(seen <= view.size() + 1);
        }
        check(next > view.size() || !re.find(owned, next));
        check(seen == count);

        // a search from a place finds nothing before it
        auto later = re.find(text, from);
        if (from > view.size()) {
            check(!later);
        } else if (later) {
            check(later->begin_at() >= from);
            well_formed(found_of(*later, text), re, view, utf8);
        }

        // the whole text
        bool full = re.full_match(text);
        if (full) {
            check(contains);
        }
        std::string wrapped = "\\A(?:" + std::string(p) + ")\\z";
        auto whole = txt::regex::compile(string(wrapped));
        if (whole) {
            auto m = whole->find(text);
            check(m.has_value() == full);
            if (m) {
                check(m->begin_at() == 0 && m->end_at() == view.size());
            }
        }

        // replace and split, which walk the matches a road of their own
        check(re.replace(text, string("$0")).as_string_view() == view);
        check(re.replace_first(text, string("$0")).as_string_view() == view);
        // the pieces are slices of the text, which has an owner (the exact
        // buffer's, tests/fuzz/input.h): every piece with bytes holds the
        // text's owner and lies in the text's bytes, the pieces in order
        // and apart, the first at the text's start and the last at its end
        // when they have bytes; an empty piece is the empty slice, without
        // an owner, as every empty piece of a slice or a string is (DESIGN
        // 1025; split.md). Until package 1212 every piece was checked
        // against the first one's owner and place (DESIGN 758), which every
        // empty first piece tripped since 1025 (item 1368)
        auto pieces = re.split(text);
        check(pieces.size() == count + 1);
        std::string joined;
        size_t at = 0;
        for (size_t i = 0; i < pieces.size(); ++i) {
            const auto& piece = pieces[i];
            if (piece.empty()) {
                check(!piece.owner() && piece.size() == 0);
                continue;
            }
            check(piece.owner() == text.owner());
            check(piece.data() >= text.data() && piece.data() + piece.size() <= text.data() + view.size());
            size_t piece_at = size_t(piece.data() - text.data());
            check(piece_at >= at);
            check(i != 0 || piece_at == 0);
            check(i + 1 != pieces.size() || piece_at + piece.size() == view.size());
            at = piece_at + piece.size();
            joined.append(piece.data(), piece.size());
        }
        check(re.replace(text, string("")).as_string_view() == joined);
        size_t limit = 1 + from % 4;
        check(re.split(text, limit).size() <= limit);
    }

    namespace d = txt::detail;

    // The compiler's three walks as they were before package 1212: a call a
    // node of the tree (RegexCompiler's _walk, _repeat, _star, _star_after,
    // _anchored, _flatten and _required_run, their counting and their
    // ceilings), writing into instructions of its own
    struct DescentCompiler {
        const d::RegexTree& tree;
        size_t limit;
        size_t step_limit;
        std::vector<d::Inst> insts;
        d::RegexFault fault = d::RegexFault::none;
        size_t turns = 0, visits = 0, flatten_work = 0;
        bool anchored = false;
        std::string required;
        bool required_at_start = false;

        static constexpr char32_t Opaque = 0x200000;

        bool bad() const {
            return fault != d::RegexFault::none;
        }

        uint32_t here() const {
            return uint32_t(insts.size());
        }

        uint32_t emit(d::Inst i) {
            if (insts.size() >= limit) {
                fault = d::RegexFault::too_large;
            }
            insts.push_back(i);
            return uint32_t(insts.size() - 1);
        }

        bool turn() {
            if (++turns > d::MaxRegexExpansion || turns + visits > step_limit) {
                fault = d::RegexFault::too_large;
                return false;
            }
            return true;
        }

        void compile() {
            if (d::program_length(tree) > limit) {
                fault = d::RegexFault::too_large;
                return;
            }
            emit(d::Inst{d::Opcode::save, false, false, {}, 0, 0, 0});
            walk(tree.root);
            d::Inst close;
            close.op = d::Opcode::save;
            close.x = 1;
            emit(close);
            emit(d::Inst{d::Opcode::match, false, false, {}, 0, 0, 0});
            if (bad()) {
                return;
            }
            anchored = anchored_at(tree.root);
            required_run();
        }

        void walk(uint32_t index) {
            if (bad() || index == d::NoNode) {
                return;
            }
            if (++visits > d::MaxRegexVisits || turns + visits > step_limit) {
                fault = d::RegexFault::too_large;
                return;
            }
            const d::Node& n = tree.nodes[index];
            d::Inst i;
            switch (n.kind) {
            case d::NodeKind::empty:
                return;
            case d::NodeKind::literal:
                i.op = d::Opcode::literal;
                i.ch = n.literal;
                i.fold = n.fold;
                emit(i);
                return;
            case d::NodeKind::any:
                i.op = d::Opcode::any;
                i.newline = n.newline;
                emit(i);
                return;
            case d::NodeKind::klass:
                i.op = d::Opcode::klass;
                i.x = n.index;
                emit(i);
                return;
            case d::NodeKind::assertion:
                i.op = d::Opcode::check;
                i.assertion = n.assertion;
                emit(i);
                return;
            case d::NodeKind::concat:
                for (uint32_t kid : tree.kids_of(n)) {
                    walk(kid);
                }
                return;
            case d::NodeKind::alternate: {
                std::vector<uint32_t> leaving;
                for (size_t k = 0; k + 1 < n.count; ++k) {
                    d::Inst sp;
                    sp.op = d::Opcode::split;
                    uint32_t at = emit(sp);
                    insts[at].x = here();
                    walk(tree.kid(n, k));
                    d::Inst j;
                    j.op = d::Opcode::jump;
                    leaving.push_back(emit(j));
                    insts[at].y = here();
                    if (bad()) {
                        return;
                    }
                }
                walk(tree.kid(n, n.count - 1));
                for (uint32_t at : leaving) {
                    insts[at].x = here();
                }
                return;
            }
            case d::NodeKind::capture: {
                d::Inst open;
                open.op = d::Opcode::save;
                open.x = 2 * n.index;
                emit(open);
                walk(tree.kid(n));
                d::Inst close;
                close.op = d::Opcode::save;
                close.x = 2 * n.index + 1;
                emit(close);
                return;
            }
            case d::NodeKind::repeat:
                repeat(n);
                return;
            }
        }

        void repeat(const d::Node& n) {
            uint32_t body = tree.kid(n);
            uint32_t last = 0;
            for (uint32_t k = 0; k < n.min && !bad(); ++k) {
                if (!turn()) {
                    return;
                }
                last = here();
                walk(body);
            }
            if (bad()) {
                return;
            }
            if (n.max == d::Unbounded) {
                if (n.min > 0) {
                    d::Inst sp;
                    sp.op = d::Opcode::split;
                    uint32_t at = emit(sp);
                    uint32_t out = here();
                    insts[at].x = n.greedy ? last : out;
                    insts[at].y = n.greedy ? out : last;
                } else {
                    uint32_t loop = here();
                    d::Inst sp;
                    sp.op = d::Opcode::split;
                    uint32_t at = emit(sp);
                    uint32_t enter = here();
                    walk(body);
                    d::Inst j;
                    j.op = d::Opcode::jump;
                    j.x = loop;
                    emit(j);
                    uint32_t out = here();
                    insts[at].x = n.greedy ? enter : out;
                    insts[at].y = n.greedy ? out : enter;
                }
                return;
            }
            std::vector<uint32_t> leaving;
            for (uint32_t k = n.min; k < n.max && !bad(); ++k) {
                if (!turn()) {
                    break;
                }
                d::Inst sp;
                sp.op = d::Opcode::split;
                uint32_t at = emit(sp);
                leaving.push_back(at);
                insts[at].x = here();
                walk(body);
            }
            for (uint32_t at : leaving) {
                if (n.greedy) {
                    insts[at].y = here();
                } else {
                    insts[at].y = insts[at].x;
                    insts[at].x = here();
                }
            }
        }

        bool anchored_at(uint32_t index) const {
            if (index == d::NoNode) {
                return false;
            }
            const d::Node& n = tree.nodes[index];
            switch (n.kind) {
            case d::NodeKind::assertion:
                return n.assertion == d::AssertionKind::begin_text;
            case d::NodeKind::concat:
                for (uint32_t kid : tree.kids_of(n)) {
                    const d::Node& k = tree.nodes[kid];
                    if (anchored_at(kid)) {
                        return true;
                    }
                    if (!(k.kind == d::NodeKind::repeat && k.min == 0) && k.kind != d::NodeKind::empty) {
                        return false;
                    }
                }
                return false;
            case d::NodeKind::capture:
                return anchored_at(tree.kid(n));
            case d::NodeKind::repeat:
                return n.min >= 1 && anchored_at(tree.kid(n));
            case d::NodeKind::alternate:
                for (uint32_t kid : tree.kids_of(n)) {
                    if (!anchored_at(kid)) {
                        return false;
                    }
                }
                return n.count != 0;
            default:
                return false;
            }
        }

        void flatten(uint32_t index, std::vector<char32_t>& out, size_t depth, size_t& work, size_t cap) const {
            if (index == d::NoNode || depth > d::MaxRegexDepth || out.size() > 512 || ++work > cap) {
                out.push_back(Opaque);
                return;
            }
            const d::Node& n = tree.nodes[index];
            switch (n.kind) {
            case d::NodeKind::empty:
            case d::NodeKind::assertion:
                return;
            case d::NodeKind::literal:
                out.push_back(n.fold || n.literal == utf8::replacement ? Opaque : n.literal);
                return;
            case d::NodeKind::any:
            case d::NodeKind::klass:
            case d::NodeKind::alternate:
                out.push_back(Opaque);
                return;
            case d::NodeKind::concat:
                for (uint32_t kid : tree.kids_of(n)) {
                    flatten(kid, out, depth + 1, work, cap);
                }
                return;
            case d::NodeKind::capture:
                flatten(tree.kid(n), out, depth + 1, work, cap);
                return;
            case d::NodeKind::repeat:
                if (n.min == n.max && n.min <= 8) {
                    for (uint32_t k = 0; k < n.min; ++k) {
                        flatten(tree.kid(n), out, depth + 1, work, cap);
                    }
                    return;
                }
                if (n.min >= 1) {
                    flatten(tree.kid(n), out, depth + 1, work, cap);
                }
                out.push_back(Opaque);
                return;
            }
        }

        void required_run() {
            std::vector<char32_t> flat;
            size_t work = 0;
            const size_t used = turns + visits;
            const size_t left = step_limit > used ? step_limit - used : 0;
            flatten(tree.root, flat, 0, work, left < d::MaxRegexExpansion ? left : d::MaxRegexExpansion);
            flatten_work = work;
            std::string best, run;
            bool at_start = true;
            auto close = [&] {
                if (run.size() > best.size()) {
                    best = run;
                    required_at_start = at_start;
                }
                run.clear();
                at_start = false;
            };
            for (char32_t c : flat) {
                if (c == Opaque || run.size() > 1024) {
                    close();
                    continue;
                }
                utf8::encoded e(c);
                for (size_t k = 0; k < e.size; ++k) {
                    run.push_back(e.bytes[k]);
                }
            }
            close();
            required = best;
        }
    };

    // The walks on their stacks against the descent, on the pattern's tree
    // under the default ceilings and under small ones the input chooses
    void same_program(std::string_view p, size_t from) {
        // the harness's own check, outside the meter: the compile below
        // meters the compiler, once
        sgcl_fuzz::unmetered off;
        d::RegexTree tree;
        if (d::RegexParser(p).parse(tree)) {
            return;
        }
        const size_t limits[][2] = {{d::MaxRegexInsts, ~size_t(0)}, {16 + from, ~size_t(0)}, {d::MaxRegexInsts, 1 + from * 7}};
        for (const auto& l : limits) {
            DescentCompiler old{tree, l[0], l[1]};
            old.compile();
            d::RegexTree copy = tree;   // the compile moves the classes out of its tree
            d::Program prog;
            d::RegexCompiler now(copy, prog, l[0], l[1]);
            const d::RegexFaultAt f = now.compile();
            check(f.fault == old.fault);
            check(now.steps() == old.turns + old.visits + old.flatten_work);
            if (f) {
                continue;
            }
            check(prog.insts.size() == old.insts.size());
            for (size_t k = 0; k < old.insts.size(); ++k) {
                const d::Inst& a = prog.insts[k];
                const d::Inst& b = old.insts[k];
                check(a.op == b.op && a.fold == b.fold && a.newline == b.newline && a.assertion == b.assertion
                      && a.ch == b.ch && a.x == b.x && a.y == b.y);
            }
            check(prog.anchored == old.anchored);
            check(prog.required == old.required);
            check(prog.required_at_start == old.required_at_start);
        }
    }

    void compiling(std::string_view p, std::string_view text, size_t from) {
        same_program(p, from);
        auto re = txt::regex::compile(string(p));
        if (!re) {
            check(!re.error().message().empty());
            check(re.error().offset() <= p.size());
            return;
        }
        // the length counted off the tree before the program is written
        // (txt::detail::program_length: the room taken, a pattern past a
        // ceiling refused, fix-jsonpath-repeat) is the program's
        {
            txt::detail::RegexTree tree;
            check(!txt::detail::RegexParser(p).parse(tree));
            check(txt::detail::program_length(tree) == re->program_size());
        }
        // linear, and kept well inside the clock: the text held to a
        // budget of instructions times bytes
        size_t budget = 400000 / (re->program_size() + 1);
        // the text searched where it lies: a buffer of exactly its size
        // (tests/fuzz/input.h), its first `budget` bytes copied into one of
        // their own where it is longer
        sgcl_fuzz::exact cut(text.data(), text.size() <= budget ? text.size() : budget);
        string_slice subject = cut.chars();
        matching(*re, p, subject, from);
#ifdef SGCL_FUZZ_PCRE2
        against_pcre2(*re, p, subject);
#endif
    }
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    if (size < 1 || size > (size_t(1) << 20)) {
        return 0;
    }
    size_t from = data[0];
    std::string_view rest(reinterpret_cast<const char*>(data + 1), size - 1);
    size_t nul = rest.find('\0');
    std::string_view pattern = rest.substr(0, nul);
    std::string_view text = nul == std::string_view::npos ? std::string_view() : rest.substr(nul + 1);
    // the pattern read from a copy of its own, the text from a buffer of
    // exactly its size (compiling copies a cut of it into one)
    compiling(pattern, text, from);
    return 0;
}
