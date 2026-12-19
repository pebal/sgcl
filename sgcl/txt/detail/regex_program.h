//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/detail/byte_class.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/small_vector.h>
#include <sgcl/core/string.h>
#include <sgcl/core/unicode.h>
#include <sgcl/core/utf8.h>
#include <sgcl/core/vector.h>
#include <sgcl/txt/detail/regex_ast.h>
#include <sgcl/txt/detail/skip_table.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

// The tree turned into a program: a list of instructions for a machine
// that has a position in the text, a program counter and nothing else.
// Thompson's construction, with Pike's two additions — an instruction that
// writes down where a group began or ended, and an ordering of the
// branches so that the machine can answer what a backtracking engine would
// have answered without backtracking.
//
// Five instructions do the matching (a code point, a class, any code
// point, a place in the text, "this is a match") and three do the control
// (split, jump, save). Nothing in here can loop without consuming a code
// point unless the machine notices, which is the whole guarantee: the
// matcher visits each instruction at most once per position in the text,
// so the work is the length of the text times the length of the program,
// and no pattern can make it more.
namespace sgcl::inline v1::txt::detail {
    enum class Opcode : uint8_t {
        literal,    // ch, fold: one code point
        klass,      // x: which class
        any,        // newline: whether a line feed counts
        split,      // x first, y second — the priority is the whole of the leftmost-first rule
        jump,       // x
        save,       // x: which slot takes the position
        check,      // assertion: a place between code points, no code point consumed
        match,
    };

    struct Inst {
        Opcode op = Opcode::match;
        bool fold = false;
        bool newline = false;
        AssertionKind assertion = AssertionKind::begin_text;
        char32_t ch = 0;
        uint32_t x = 0;
        uint32_t y = 0;
    };
    static_assert(sizeof(Inst) == 16, "an instruction is 16 bytes (Program::units, the budgets of JSONPath's patterns)");

    // What a program is beside its instructions, its classes, its group
    // names and its required run: the facts the compiler works out once
    // and the machine reads, the same in the program the compiler writes
    // (Program) and in the one a compiled regex keeps (KeptProgram)
    struct ProgramFacts {
        uint32_t groups = 0;
        uint32_t start = 0;

        // The memory of the classes: each class and its items' room
        // (CharClass::bytes). A class instruction is 16 bytes like any
        // other, but what it points at is 48 bytes and its items more, so
        // a caller that budgets programs (a JSONPath query's patterns)
        // counts these too: units() below. The bytes of the classes as
        // the compiler holds them (CharClass::bytes), which a kept
        // program's form takes no more of (KeptClass)
        size_t class_bytes = 0;

        // The machine's work a code point, at most, in instructions' worth
        // (fix-jsonpath-repeat, the review of fix-regex-class-memory R1):
        // each instruction one, and each class instruction above ASCII its
        // class's items besides, five times under the fold (slow_holds asks
        // each item of the code point and of up to four fold partners). Per
        // instruction, not per class: a class is kept once for its text,
        // and [k items]{n} is n instructions that each ask its k items, n x k
        // a code point, where units() counts n + k. Worked out once by the
        // compiler; what a caller budgeting a run over a text charges
        size_t work = 0;

        // The most entries a thread list can ever hold. Not the length of
        // the program: the machine's _add walks jump, split, save and check
        // through without storing them and only ever appends an instruction
        // that reads a code point, so the list is as long as there are such
        // instructions and no longer. It is between a sixth and four fifths
        // of the program, and it is the most rows the matcher's two lists
        // ever move up to — the group slots are a row of 2*(groups+1) words
        // each, so sizing them by the whole program was paying for the
        // splits and the saves twice over. They start at far fewer: see
        // Matcher::_grow.
        uint32_t listed = 0;

        // The deepest the walk of _add can go (Matcher::_stack): one item,
        // and one more for each split and each save it passes, each passed
        // once a walk (a split puts two back for the one it took, a save its
        // undo and what follows it; everything else one or none). The
        // stack was sized 2 x the program + 4, 48 bytes an instruction:
        // 960 KB a matcher for 20 000 instructions of literals (close-txt,
        // the regex fuzzing of 2026-10-13)
        uint32_t walk = 1;

        // Every match must begin where the text does (\A, or ^ outside
        // multiline): the search then tries one position instead of all
        // of them
        bool anchored = false;

        // The bytes a match can begin with, when they are fewer than all
        // of them. Where the thread list runs dry the search skips to the
        // next byte in this set instead of asking the program at every
        // position — which is where most of the time of an unanchored
        // search over a long text goes.
        bool first_known = false;
        uint64_t first[4] = {};

        SGCL_INLINE_HOT constexpr bool may_begin_with(uint8_t b) const noexcept {
            return (first[b >> 6] >> (b & 63)) & 1;
        }

        // The same set as nibble tables (sgcl/core/detail/byte_class.h), for
        // the skip sixteen bytes a step; first_nibbles false where the set
        // does not fit them and the skip goes a byte at a time
        uint8_t first_low[16] = {};
        uint8_t first_high[16] = {};
        bool first_nibbles = false;

        // A run of bytes every match must contain, and whether it must
        // contain it at its own beginning. Where it must, the search
        // jumps to the next occurrence of it instead of stepping a byte
        // at a time; where it need not, the run still says at once that
        // a text without it holds no match at all, which is what most
        // of a search that finds nothing is. Empty where the pattern
        // gives no such run — one that begins with a class or an
        // alternation gives none. The run itself is the program's own
        // (Program::required, KeptProgram::required)
        bool required_at_start = false;
        SkipTable required_skip;
    };

    // The program as the compiler writes it: its working form, in plain
    // memory, which a constant expression may hold too (RegexPattern reads
    // a literal pattern so in the compiler, std::vector being constexpr and
    // the managed vector not). A compile's own data, which the call frees
    // once a regex keeps its program as a KeptProgram (RULES 3.2)
    struct Program : ProgramFacts {
        std::vector<Inst> insts;
        std::vector<CharClass> classes;
        std::vector<GroupName> names;
        std::string required;

        // The program's memory in instructions' worth, 16 bytes each: its
        // instructions and its classes' bytes
        SGCL_INLINE_HOT constexpr size_t units() const noexcept {
            return insts.size() + (class_bytes + sizeof(Inst) - 1) / sizeof(Inst);
        }
    };

    // A class of a kept program: its answer for ASCII, its flags, and where
    // its items lie in the program's one block of items (KeptProgram::items).
    // 32 bytes, where the compiler's CharClass is 48 and a block of its own
    static_assert(sizeof(CharClass) == 48, "a class as the compiler holds it is 48 bytes (CharClass::bytes, Program::units)");
    struct KeptClass {
        uint64_t ascii[2] = {};   // the finished answer for 0..127, negation and folding included
        uint32_t first = 0;       // its first item in KeptProgram::items
        uint32_t count = 0;       // its items
        bool negated = false;
        bool fold = false;

        // CharClass::holds over the program's block of items
        SGCL_INLINE_HOT bool holds(char32_t c, const ClassItem* items) const noexcept {
            if (c < 128) {
                return (ascii[c >> 6] >> (c & 63)) & 1;
            }
            return items_hold(items + first, count, negated, fold, c);
        }
    };
    static_assert(sizeof(KeptClass) == 32, "a kept class is 32 bytes");

    // The program a compiled regex keeps, as long as the regex lives: the
    // same program as the compiler wrote, in managed memory (RULES 3.2,
    // DESIGN 1378), so that the collector's trigger counts it and a regex
    // let go of makes a cycle due as any other garbage does. The
    // instructions in one block, 16 bytes each (MaxRegexInsts, 20 000,
    // 320 000 bytes); the classes in another, 32 bytes each, and all their
    // items in a third, 16 bytes each; the group names in a fourth, 12
    // bytes each; the required run as a string. A block the program has
    // nothing for is not made. Each block is a buffer the engine gives as
    // the smallest of its size classes that holds the elements requested
    // (16 to 65 520 bytes, each class 1.33 to 2 times the one before) or,
    // past 65 520 bytes, as whole 64 KB pages (core/detail/maker.h,
    // buffer_classes): up to twice the elements' bytes just past an edge
    // (2 048 instructions, 32 768 bytes, take a 65 520-byte block; 4 096
    // take two pages), about their bytes at the ceiling (five pages,
    // 327 680 bytes). Made once from the compiler's program (assign), which the
    // compile then frees; read by the machine through raw pointers into the
    // blocks for the length of a search, which the regex's state, holding
    // this, keeps alive (Matcher). Lives where a vector may: in a managed
    // object (the states of regex and regex_set), or on a stack
    struct KeptProgram : ProgramFacts {
        sgcl::vector<Inst> insts;
        sgcl::vector<KeptClass> classes;
        sgcl::vector<ClassItem> items;
        sgcl::vector<GroupName> names;
        sgcl::string required;

        // The program's memory in instructions' worth, as Program::units
        // gives it for the program it was made from (the budgets that
        // count programs count by the compiler's form)
        SGCL_INLINE_HOT size_t units() const noexcept {
            return insts.size() + (class_bytes + sizeof(Inst) - 1) / sizeof(Inst);
        }

        // The compiler's program, kept: every block asked for at its exact
        // number of elements (the buffer is the size class or the pages
        // that hold them)
        SGCL_API void assign(const Program& p) noexcept;

        // A class appended, its items after the program's items
        SGCL_API void add_class(const CharClass& c) noexcept;
    };

    // How far up a code point whose simple case mapping lands in ASCII can
    // stand. Four of them do (U+0130, U+0131, U+017F, U+212A; the first two
    // fold to themselves alone, so only the long s and the Kelvin sign
    // reach an ASCII letter under equal_fold) and the highest
    // is the Kelvin sign, so the sweep below stops above it rather than
    // walking the million code points of Unicode at every translation unit.
    // The bound is asserted by a test that does walk all of them.
    inline constexpr char32_t AsciiFoldLimit = 0x2200;

    // A bit per ASCII code point some code point above U+007F folds to. Read
    // off the case tables at compile time rather than written out, so that a
    // regenerated table brings its own answer. `a` is ASCII, so equal_fold(a, d)
    // holds only when the two lowers agree or the two uppers do; the ASCII
    // code points sharing a lower L are L and to_upper(L), and those sharing
    // an upper U are U and to_lower(U), which is what the four marks are.
    constexpr auto ascii_folds_outside() noexcept {
        std::array<uint64_t, 2> mask{};
        auto mark = [&mask](char32_t a) {
            if (a < 128) {
                mask[a >> 6] |= uint64_t(1) << (a & 63);
            }
        };
        for (char32_t d = 128; d < AsciiFoldLimit; ++d) {
            if ((d | 1) == 0x131) {
                continue;          // İ and ı map into ASCII but fold to themselves alone (equal_fold)
            }
            char32_t lo = unicode::to_lower(d);
            char32_t up = unicode::to_upper(d);
            if (lo < 128) {
                mark(lo);
                mark(unicode::to_upper(lo));
            }
            if (up < 128) {
                mark(up);
                mark(unicode::to_lower(up));
            }
        }
        return mask;
    }

    inline constexpr auto AsciiFoldsOutside = ascii_folds_outside();

    // The instructions RegexCompiler writes for a tree, counted off the
    // tree before any is written (fix-jsonpath-repeat): a counted
    // repetition spells its body out, so a program is its bytes multiplied
    // through the nesting ((x{100}){150}: 13 bytes, 15 003 instructions,
    // 240 KB), and a ceiling checked as the instructions were written let
    // the room grow by doubling to the ceiling first (512 KB beside the
    // 256 KB it grew from) — and a caller budgeting many programs (a JSONPath
    // query's) paid that for a pattern it then refused. Counted here, a
    // program past its ceiling is refused with nothing allocated and one
    // within it gets its exact room.
    //
    // One pass over the arena, which holds every node after its children
    // (the parser adds a node once its children are made), each node's
    // count from its children's, so no recursion; four bytes a node for the
    // counts, gone before the program's room is taken. Each count as the
    // walk writes it: an atom 1; a concatenation its parts; an alternation
    // its branches and a split and a jump for each but the last; a capture
    // its body and two saves; a repetition {n,m} n bodies and m - n
    // guarded ones (a split each), {n,} n bodies and a split, {0,} a split,
    // the body and a jump; and the program's own three (two saves, match).
    // Held at 2^32 - 1: far past every ceiling, and no product overflows
    constexpr size_t program_length(const RegexTree& tree) noexcept {
        constexpr uint64_t Held = 0xFFFFFFFFu;
        std::vector<uint32_t> count(tree.nodes.size());
        auto of = [&](uint32_t kid) noexcept -> uint64_t {
            return kid < count.size() ? count[kid] : 0;
        };
        for (size_t i = 0; i < tree.nodes.size(); ++i) {
            const Node& n = tree.nodes[i];
            uint64_t c = 0;
            switch (n.kind) {
            case NodeKind::empty:
                break;
            case NodeKind::literal:
            case NodeKind::any:
            case NodeKind::klass:
            case NodeKind::assertion:
                c = 1;
                break;
            case NodeKind::concat:
            case NodeKind::alternate:
                for (uint32_t kid : tree.kids_of(n)) {
                    c += of(kid);
                    c = c < Held ? c : Held;
                }
                if (n.kind == NodeKind::alternate && n.count > 1) {
                    c += 2 * uint64_t(n.count - 1);
                }
                break;
            case NodeKind::capture:
                c = of(tree.kid(n)) + 2;
                break;
            case NodeKind::repeat: {
                const uint64_t body = of(tree.kid(n));   // held: n and m are at most MaxRegexRepeat
                c = n.min * body;
                if (n.max == Unbounded) {
                    c += n.min > 0 ? 1 : body + 2;
                } else {
                    c += uint64_t(n.max - n.min) * (body + 1);
                }
                break;
            }
            }
            count[i] = uint32_t(c < Held ? c : Held);
        }
        const uint64_t all = (tree.root == NoNode ? 0 : of(tree.root)) + 3;
        return size_t(all < Held ? all : Held);
    }

    // The tree walked once, depth first, writing instructions as it goes.
    // A {n,m} is spelled out here rather than counted at match time: the
    // machine has no counter, and giving it one is exactly the door
    // through which a pattern could cost more than linear time.
    class RegexCompiler {
    public:
        // limit: the instructions the program may take, MaxRegexInsts or
        // fewer (a caller's budget for many patterns: a JSONPath query's,
        // fix-fuzz-five B8); past it too_large, the room never grown past
        // it. step_limit: the compiler's own steps (the turns of spelled-out
        // repetitions and the nodes visited, B9) on top of their own
        // ceilings, none by default: a body that writes nothing turns
        // without an instruction ((((){46}){46}){46}: 97 336 turns for a
        // program of 3), so a budget of instructions alone does not bound
        // the work; past it too_large
        //
        // The tree's classes are moved into the program, not copied: the
        // tree is spent by the compile (fix-regex-class-memory)
        SGCL_INLINE_HOT constexpr RegexCompiler(RegexTree& tree, Program& out, size_t limit = MaxRegexInsts,
                                                 size_t step_limit = ~size_t(0)) noexcept
        : _tree(tree)
        , _out(out)
        , _limit(limit < MaxRegexInsts ? limit : MaxRegexInsts)
        , _step_limit(step_limit) {
        }

        // The steps the compile took: turns, visits and the spelling-out
        // of the required run (_flatten's)
        SGCL_INLINE_HOT constexpr size_t steps() const noexcept {
            return _turns + _visits + _flatten_work;
        }

        // Whether a compile refused too_large by its steps passed the
        // engine's own ceilings on them (MaxRegexExpansion turns,
        // MaxRegexVisits visits) rather than the caller's step_limit: the
        // first one passed stopped it
        SGCL_INLINE_HOT constexpr bool past_own_steps() const noexcept {
            return _turns > MaxRegexExpansion || _visits > MaxRegexVisits;
        }

        constexpr RegexFaultAt compile() noexcept {
            _out.classes = std::move(_tree.classes);
            _out.classes.shrink_to_fit();   // kept as long as the regex: no room past its classes
            _out.class_bytes = 0;
            for (const CharClass& c : _out.classes) {
                _out.class_bytes += c.bytes();
            }
            _out.names = _tree.names;
            _out.groups = _tree.groups;
            _out.start = 0;
            // the program's length before a word of it is written: past
            // the limit refused with nothing allocated, within it its exact
            // room (program_length; fix-jsonpath-repeat)
            const size_t length = program_length(_tree);
            if (length > _limit) {
                _fault = RegexFault::too_large;
                return {_fault, 0};
            }
            _out.insts.reserve(length);
            _emit(Inst{Opcode::save, false, false, {}, 0, 0, 0});
            _walk(_tree.root);
            Inst close;
            close.op = Opcode::save;
            close.x = 1;
            _emit(close);
            _emit(Inst{Opcode::match, false, false, {}, 0, 0, 0});
            if (_bad()) {
                return {_fault, 0};
            }
            _out.work = _out.insts.size();
            for (const Inst& i : _out.insts) {
                if (i.op == Opcode::klass) {
                    const CharClass& c = _out.classes[i.x];
                    _out.work += c.items.size() * (c.fold ? 5 : 1);
                }
            }
            _out.anchored = _anchored(_tree.root);
            _out.listed = _listed();
            _out.walk = _walk_depth();
            _out.insts.shrink_to_fit();   // kept as long as the regex: no room past its instructions
            _first_bytes();
            _required_run();
            return {};
        }

    private:
        SGCL_INLINE_HOT constexpr bool _bad() const noexcept {
            return _fault != RegexFault::none;
        }

        SGCL_INLINE_HOT constexpr uint32_t _here() const noexcept {
            return uint32_t(_out.insts.size());
        }

        // Past the limit the fault is raised but the instruction is still
        // written: every walk below returns the moment it sees a fault,
        // so only a handful more can follow, and the indices already
        // handed out stay pointing at what they were meant to. Nothing of
        // such a program is ever run.
        SGCL_INLINE_HOT constexpr uint32_t _emit(Inst i) noexcept {
            if (_out.insts.size() >= _limit) {
                _fault = RegexFault::too_large;
            }
            if (_out.insts.size() == _out.insts.capacity()) [[unlikely]] {
                // not reached: compile() took the program's exact room
                // (program_length); kept as doubling, never past the
                // ceiling and the handful a fault lets through
                const size_t room = _out.insts.capacity() * 2;
                _out.insts.reserve(room < 16 ? 16 : room < _limit + 64 ? room : _limit + 64);
            }
            _out.insts.push_back(i);
            return uint32_t(_out.insts.size() - 1);
        }

        // A node of the tree on the walk's stack (DESIGN 549, 1212), which
        // replaced a descent of calls, a frame a level of the pattern's
        // nesting: 20 bytes a level, on the heap past the vector's room;
        // the walks take about 2 KB of the thread's stack at 200 levels
        // (MaxRegexDepth) in Release. Trivial, every field given where a
        // step is made: the stack's inline room is then left unwritten
        // until a step lands in it, where member initialisers would zero
        // all of it on every walk
        struct WalkStep {
            uint32_t node;
            uint32_t k;      // concat, alternate: the kid it is at; repeat: the copies written
            uint32_t at;     // alternate: the split of its branch; repeat: its last copy, or its star's split
            uint32_t mark;   // alternate, repeat: where its splits and jumps waiting in `leaving` begin
            uint8_t phase;   // what it does when its kid is done
        };

        // The phases of a repetition on the walk's stack
        static constexpr uint8_t RepeatNeeded = 0;    // the n copies that must be there
        static constexpr uint8_t RepeatGuarded = 1;   // the m - n that may be
        static constexpr uint8_t RepeatStar = 2;      // the body of a {0,}

        // The walks' stacks: where the program runs core's explicit-stack
        // helper, 32 steps inline and the rest on the heap, so a pattern of
        // ordinary nesting allocates nothing for them; where the compiler
        // is evaluated as a constant (RegexPattern, consteval) a
        // std::vector, which a constant expression may hold. The same walk
        // either way
        template<class T>
        using RunStack = sgcl::detail::SmallVector<T, 32>;
        template<class T>
        using ConstantStack = std::vector<T>;

        // A node opened by the walk: its visit counted and its own
        // instructions written (a capture's opening save); true where its
        // kids need a step. Per node of the tree, inline in the walk's loop
        SGCL_INLINE_HOT constexpr bool _open_node(const Node& n) noexcept {
            if (++_visits > MaxRegexVisits || _turns + _visits > _step_limit) {
                _fault = RegexFault::too_large;
                return false;
            }
            Inst i;
            switch (n.kind) {
            case NodeKind::empty:
                return false;
            case NodeKind::literal:
                i.op = Opcode::literal;
                i.ch = n.literal;
                i.fold = n.fold;
                _emit(i);
                return false;
            case NodeKind::any:
                i.op = Opcode::any;
                i.newline = n.newline;
                _emit(i);
                return false;
            case NodeKind::klass:
                i.op = Opcode::klass;
                i.x = n.index;
                _emit(i);
                return false;
            case NodeKind::assertion:
                i.op = Opcode::check;
                i.assertion = n.assertion;
                _emit(i);
                return false;
            case NodeKind::capture:
                i.op = Opcode::save;
                i.x = 2 * n.index;
                _emit(i);
                return true;
            case NodeKind::concat:
            case NodeKind::alternate:
            case NodeKind::repeat:
                return true;
            }
            return false;
        }

        SGCL_INLINE_HOT static constexpr bool _has_kids(const Node& n) noexcept {
            return n.kind == NodeKind::capture || n.kind == NodeKind::concat || n.kind == NodeKind::alternate
                || n.kind == NodeKind::repeat;
        }

        // The tree walked depth first, writing instructions as it goes, a
        // node with kids a step on an explicit stack: the same instructions
        // in the same order, the same visits and turns counted, as a call a
        // node would write and count. A fault ends the walk at once:
        // nothing of such a program is run, and after it the calls counted
        // nothing more either
        template<template<class> class Stack>
        constexpr void _walk_on(uint32_t root) noexcept {
            Stack<WalkStep> steps;
            Stack<uint32_t> leaving;   // the splits and jumps of the steps that wait for where they leave to
            // The node to open next (NoNode: none): its visit counted and its own
            // instructions written at the top of the loop, a step pushed for its
            // kids. Opened in the loop itself, not by a call: a call per node
            // cost more than the descent did (fix round 1)
            uint32_t next = root;
            for (;;) {
                if (next != NoNode) {
                    if (_bad()) {
                        return;
                    }
                    if (_open_node(_tree.nodes[next])) {
                        steps.push_back(WalkStep{next, 0, 0, uint32_t(leaving.size()), 0});
                    }
                    next = NoNode;
                }
                if (steps.empty() || _bad()) {
                    return;
                }
                WalkStep& s = steps[steps.size() - 1];
                const Node& n = _tree.nodes[s.node];
                switch (n.kind) {
                case NodeKind::concat:
                    // the pieces without kids written here, one after another;
                    // the first with kids opened at the top of the loop
                    while (s.k < n.count) {
                        const uint32_t kid = _tree.kid(n, s.k++);
                        if (kid == NoNode) {
                            continue;
                        }
                        if (_bad()) {
                            return;
                        }
                        const Node& c = _tree.nodes[kid];
                        if (_has_kids(c)) {
                            next = kid;
                            break;
                        }
                        _open_node(c);
                    }
                    if (next != NoNode) {
                        continue;
                    }
                    break;
                case NodeKind::alternate:
                    // L: split a, next; a; jump out; next: … the last branch; out:
                    if (s.phase == 1) {
                        if (s.k + 1 < n.count) {
                            Inst j;
                            j.op = Opcode::jump;
                            leaving.push_back(_emit(j));
                            _out.insts[s.at].y = _here();
                            ++s.k;
                            s.phase = 0;
                            continue;
                        }
                        for (size_t w = s.mark; w < leaving.size(); ++w) {
                            _out.insts[leaving[w]].x = _here();
                        }
                        leaving.resize(s.mark);
                        break;
                    }
                    s.phase = 1;
                    if (s.k + 1 < n.count) {
                        Inst sp;
                        sp.op = Opcode::split;
                        s.at = _emit(sp);
                        _out.insts[s.at].x = _here();
                    }
                    next = _tree.kid(n, s.k);
                    continue;
                case NodeKind::capture:
                    if (s.phase == 0) {
                        s.phase = 1;
                        next = _tree.kid(n);
                        continue;
                    } else {
                        Inst close;
                        close.op = Opcode::save;
                        close.x = 2 * n.index + 1;
                        _emit(close);
                    }
                    break;
                case NodeKind::repeat:
                    // {n,m}: n copies; m - n guarded by a split that can
                    // leave, all leaving to the same place. {n,}: n copies,
                    // the last one repeated by a split after it, or for
                    // {0,} L: split body, out; body; jump L; out:
                    if (s.phase == RepeatNeeded) {
                        if (s.k < n.min) {
                            if (!_turn()) {
                                return;
                            }
                            s.at = _here();
                            ++s.k;
                            next = _tree.kid(n);
                            continue;
                        }
                        if (n.max == Unbounded && n.min > 0) {
                            // the last copy written is the one that
                            // repeats: a whole copy fewer than a star
                            _star_after(s.at, n.greedy);
                            break;
                        }
                        if (n.max == Unbounded) {
                            Inst sp;
                            sp.op = Opcode::split;
                            s.at = _emit(sp);
                            s.phase = RepeatStar;
                            next = _tree.kid(n);
                            continue;
                        }
                        s.phase = RepeatGuarded;
                        s.mark = uint32_t(leaving.size());
                    }
                    if (s.phase == RepeatGuarded) {
                        if (s.k < n.max) {
                            if (!_turn()) {
                                return;
                            }
                            Inst sp;
                            sp.op = Opcode::split;
                            uint32_t at = _emit(sp);
                            leaving.push_back(at);
                            _out.insts[at].x = _here();
                            ++s.k;
                            next = _tree.kid(n);
                            continue;
                        }
                        for (size_t w = s.mark; w < leaving.size(); ++w) {
                            Inst& g = _out.insts[leaving[w]];
                            if (n.greedy) {
                                g.y = _here();
                            } else {
                                g.y = g.x;
                                g.x = _here();
                            }
                        }
                        leaving.resize(s.mark);
                        break;
                    }
                    {
                        // the star's body is written
                        Inst j;
                        j.op = Opcode::jump;
                        j.x = s.at;
                        _emit(j);
                        const uint32_t enter = s.at + 1;
                        const uint32_t out = _here();
                        _out.insts[s.at].x = n.greedy ? enter : out;
                        _out.insts[s.at].y = n.greedy ? out : enter;
                    }
                    break;
                default:
                    break;
                }
                steps.resize(steps.size() - 1);
            }
        }

        // Defined after the walk it picks: a member template's body has to be
        // parsed before a constant evaluation reaches it, or a parse without
        // the precompiled header (the rules lint's) finds it undefined there
        constexpr void _walk(uint32_t root) noexcept {
            if (std::is_constant_evaluated()) {
                _walk_on<ConstantStack>(root);
            } else {
                _walk_on<RunStack>(root);
            }
        }

        // One turn of a spelled-out repetition, counted whether or not it
        // wrote anything. The instruction ceiling cannot stand in for this:
        // it is _emit that raises it, so a body emitting nothing — (?:),
        // (?i:), a group holding only a flag — never reaches it, and the
        // turns of such a body multiply through the nesting unchecked.
        // (?:(?:(?:(?:){1000}){1000}){1000}){1000} is forty bytes and 10^12
        // turns, and the depth limit of 200 allows 1000^200.
        SGCL_INLINE_HOT constexpr bool _turn() noexcept {
            if (++_turns > MaxRegexExpansion || _turns + _visits > _step_limit) {
                _fault = RegexFault::too_large;
                return false;
            }
            return true;
        }

        // The last copy of the body has just been written and begins at
        // `loop`: split loop, out — so that copy is the one repeated
        constexpr void _star_after(uint32_t loop, bool greedy) noexcept {
            Inst s;
            s.op = Opcode::split;
            uint32_t at = _emit(s);
            uint32_t out = _here();
            _out.insts[at].x = greedy ? loop : out;
            _out.insts[at].y = greedy ? out : loop;
        }

        // How many instructions the machine's _add can ever put in a thread
        // list: the ones that read a code point, and `match`. Everything
        // else it walks through without storing, so a list can hold no more
        // than these however long the program is.
        constexpr uint32_t _listed() const noexcept {
            uint32_t n = 0;
            for (const Inst& i : _out.insts) {
                if (i.op == Opcode::literal || i.op == Opcode::klass
                    || i.op == Opcode::any || i.op == Opcode::match) {
                    ++n;
                }
            }
            return n ? n : 1;
        }

        constexpr uint32_t _walk_depth() const noexcept {
            uint32_t n = 1;
            for (const Inst& i : _out.insts) {
                n += i.op == Opcode::split || i.op == Opcode::save;
            }
            return n;
        }

        // Whether every match must begin where the text does: every path
        // through the tree ends at \A. A capture and a repetition that
        // must be there once are their body; a concatenation is its first
        // piece that cannot match nothing (one that can is never anchored
        // itself, so the anchor may only be the next one's); an
        // alternation is all its branches, each waiting on a stack while
        // the one before is followed (DESIGN 1212)
        template<template<class> class Stack>
        constexpr bool _anchored_on(uint32_t index) const noexcept {
            Stack<uint32_t> waiting;
            for (;;) {
                if (index == NoNode) {
                    return false;
                }
                const Node& n = _tree.nodes[index];
                switch (n.kind) {
                case NodeKind::assertion:
                    if (n.assertion != AssertionKind::begin_text) {
                        return false;
                    }
                    if (waiting.empty()) {
                        return true;
                    }
                    index = waiting[waiting.size() - 1];
                    waiting.resize(waiting.size() - 1);
                    continue;
                case NodeKind::concat: {
                    uint32_t piece = NoNode;
                    for (uint32_t kid : _tree.kids_of(n)) {
                        const Node& k = _tree.nodes[kid];
                        if (!(k.kind == NodeKind::repeat && k.min == 0) && k.kind != NodeKind::empty) {
                            piece = kid;
                            break;
                        }
                    }
                    index = piece;
                    continue;
                }
                case NodeKind::capture:
                    index = _tree.kid(n);
                    continue;
                case NodeKind::repeat:
                    if (n.min < 1) {
                        return false;
                    }
                    index = _tree.kid(n);
                    continue;
                case NodeKind::alternate:
                    if (n.count == 0) {
                        return false;
                    }
                    for (size_t k = n.count - 1; k > 0; --k) {
                        waiting.push_back(_tree.kid(n, k));
                    }
                    index = _tree.kid(n, 0);
                    continue;
                default:
                    return false;
                }
            }
        }

        // Defined after the walk it picks: a member template's body has to be
        // parsed before a constant evaluation reaches it, or a parse without
        // the precompiled header (the rules lint's) finds it undefined there
        constexpr bool _anchored(uint32_t index) const noexcept {
            if (std::is_constant_evaluated()) {
                return _anchored_on<ConstantStack>(index);
            }
            return _anchored_on<RunStack>(index);
        }

        // The longest run of bytes every match must contain, read off the
        // tree rather than off the program: the tree still says which
        // pieces stand one after another, where the program has already
        // turned that into jumps. Everything that consumes a code point
        // but is not one fixed code point — a class, a dot, an
        // alternation, a repetition that may be skipped — breaks the run
        // and the scan goes on after it, since a concatenation must
        // match all of its pieces in order however wide each one is. An
        // assertion breaks nothing: it consumes nothing, so the literals
        // on either side of it are still next to each other in the text.
        static constexpr char32_t Opaque = 0x200000;

        // `work` counts every call, not every character written, because the
        // spelling-out below multiplies through the nesting the same way
        // _repeat's does and for the same reason: a body that writes nothing
        // makes `out` no longer, so the guard on out.size() never fires and
        // (?:(?:(?:){8}){8}){8}... walks 8^depth times having written nothing.
        // Running out of budget breaks the run, which only ever shortens the
        // required string and can never pass over a match.
        //
        // A node with kids is a step on an explicit stack (DESIGN 1212),
        // MaxRegexDepth + 1 of them at most: the same pieces in the same
        // order, and the same work counted, as a call a node would write.
        // Trivial, as WalkStep is
        struct FlatStep {
            uint32_t node;
            uint32_t depth;
            uint32_t done;      // the kids (or turns of its body) spelled out
            uint32_t total;     // the ones it spells out
            bool opaque;        // a break after them: a repetition's next turn may or may not be there
        };

        template<template<class> class Stack>
        constexpr void _flatten_on(uint32_t root, std::vector<char32_t>& out, size_t& work, size_t cap) const noexcept {
            Stack<FlatStep> steps;
            // The node to open next, while `pending`: its pieces written or a
            // step pushed for its kids, at the top of the loop rather than by a
            // call per node (fix round 1)
            uint32_t index = root;
            uint32_t depth = 0;
            bool pending = true;
            for (;;) {
                if (pending) {
                    pending = false;
                    if (index == NoNode || depth > MaxRegexDepth || out.size() > 512 || ++work > cap) {
                        out.push_back(Opaque);
                    } else {
                        const Node& n = _tree.nodes[index];
                        switch (n.kind) {
                        case NodeKind::empty:
                        case NodeKind::assertion:
                            break;
                        case NodeKind::literal:
                            // U+FFFD is also every byte of an ill-formed sequence, as
                            // the walk decodes one: no run of bytes stands for it
                            out.push_back(n.fold || n.literal == utf8::replacement ? Opaque : n.literal);
                            break;
                        case NodeKind::any:
                        case NodeKind::klass:
                        case NodeKind::alternate:
                            out.push_back(Opaque);
                            break;
                        case NodeKind::concat:
                            steps.push_back(FlatStep{index, depth, 0, n.count, false});
                            break;
                        case NodeKind::capture:
                            steps.push_back(FlatStep{index, depth, 0, 1, false});
                            break;
                        case NodeKind::repeat:
                            // a count that is exact and small is spelled out, so
                            // (ab){2} gives "abab"; anything else gives what one
                            // turn of it must be and then stops, since the next
                            // turn may or may not be there
                            if (n.min == n.max && n.min <= 8) {
                                steps.push_back(FlatStep{index, depth, 0, n.min, false});
                            } else if (n.min >= 1) {
                                steps.push_back(FlatStep{index, depth, 0, 1, true});
                            } else {
                                out.push_back(Opaque);
                            }
                            break;
                        }
                    }
                }
                if (steps.empty()) {
                    return;
                }
                FlatStep& f = steps[steps.size() - 1];
                if (f.done < f.total) {
                    const Node& n = _tree.nodes[f.node];
                    const uint32_t kid = n.kind == NodeKind::concat ? _tree.kid(n, f.done) : _tree.kid(n);
                    ++f.done;
                    index = kid;
                    depth = f.depth + 1;
                    pending = true;
                    continue;
                }
                if (f.opaque) {
                    out.push_back(Opaque);
                }
                steps.resize(steps.size() - 1);
            }
        }

        // Defined after the walk it picks: a member template's body has to be
        // parsed before a constant evaluation reaches it, or a parse without
        // the precompiled header (the rules lint's) finds it undefined there
        constexpr void _flatten(uint32_t root, std::vector<char32_t>& out, size_t& work, size_t cap) const noexcept {
            if (std::is_constant_evaluated()) {
                _flatten_on<ConstantStack>(root, out, work, cap);
            } else {
                _flatten_on<RunStack>(root, out, work, cap);
            }
        }

        constexpr void _required_run() noexcept {
            std::vector<char32_t> flat;
            size_t work = 0;
            // its own ceiling, and no more than the caller's steps left
            const size_t used = _turns + _visits;
            const size_t left = _step_limit > used ? _step_limit - used : 0;
            _flatten(_tree.root, flat, work, left < MaxRegexExpansion ? left : MaxRegexExpansion);
            _flatten_work = work;
            std::string best;
            std::string run;
            bool at_start = true;
            bool best_at_start = false;
            auto close = [&] {
                if (run.size() > best.size()) {
                    best = run;
                    best_at_start = at_start;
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
            _out.required = best;
            _out.required_at_start = best_at_start;
            if (!best.empty()) {
                _out.required_skip.prepare(best);
            }
        }

        // The set of bytes a match can begin with, worked out by walking
        // the program from its start over everything that consumes
        // nothing. An assertion is passed through rather than asked,
        // since the set only has to be large enough; reaching the match
        // instruction means the empty text matches, and then every
        // position is a candidate and the set is worth nothing.
        constexpr void _first_bytes() noexcept {
            std::vector<uint8_t> seen(_out.insts.size(), 0);
            std::vector<uint32_t> stack;
            stack.push_back(_out.start);
            bool known = true;
            while (!stack.empty() && known) {
                uint32_t pc = stack.back();
                stack.pop_back();
                if (pc >= _out.insts.size() || seen[pc]) {
                    continue;
                }
                seen[pc] = 1;
                const Inst& i = _out.insts[pc];
                switch (i.op) {
                case Opcode::jump:
                    stack.push_back(i.x);
                    break;
                case Opcode::split:
                    stack.push_back(i.x);
                    stack.push_back(i.y);
                    break;
                case Opcode::save:
                case Opcode::check:
                    stack.push_back(pc + 1);
                    break;
                case Opcode::match:
                case Opcode::any:
                    known = false;
                    break;
                case Opcode::literal:
                    _add_first(i.ch);
                    if (i.fold) {
                        _add_fold_class(i.ch);
                    }
                    break;
                case Opcode::klass: {
                    const CharClass& c = _out.classes[i.x];
                    for (char32_t b = 0; b < 128; ++b) {
                        if (c.holds(b)) {
                            _out.first[b >> 6] |= uint64_t(1) << (b & 63);
                        }
                    }
                    if (c.may_hold_non_ascii()) {
                        // every lead byte, rather than working out which:
                        // the classes that reach out of ASCII are the ones
                        // whose members cannot be listed cheaply anyway
                        _out.first[2] = ~uint64_t(0);
                        _out.first[3] = ~uint64_t(0);
                    }
                    break;
                }
                }
            }
            _out.first_known = known;
            if (!known) {
                _out.first[0] = _out.first[1] = _out.first[2] = _out.first[3] = 0;
            }
            _out.first_nibbles = known && sgcl::detail::nibble_tables(_out.first, _out.first_low, _out.first_high);
        }

        // A code point's first byte; U+FFFD's are every byte above ASCII,
        // which is what a byte of an ill-formed sequence decodes as
        constexpr void _add_first(char32_t c) noexcept {
            if (c == utf8::replacement) {
                _out.first[2] = ~uint64_t(0);
                _out.first[3] = ~uint64_t(0);
                return;
            }
            utf8::encoded e(c);
            uint8_t b = uint8_t(e.bytes[0]);
            _out.first[b >> 6] |= uint64_t(1) << (b & 63);
        }

        // Every byte a code point equal_fold takes for `ch` can begin with.
        //
        // The three-line version this replaces added ch, its lower and its
        // upper, and a fold class is not always those three: equal_fold asks
        // whether the lowers agree or the uppers do, so 'k' holds U+212A the
        // Kelvin sign and 's' holds U+017F the long s (U+0130 and U+0131 are
        // equal to themselves alone since the audit of 2026-10-09, core
        // containers 2). A match beginning with one of those was passed over —
        // matches() said yes and contains() said no about the same text.
        //
        // The ASCII half is exact and costs four questions rather than the
        // hundred and twenty-eight a sweep would: an ASCII c is in the class
        // only when to_lower(c) is to_lower(ch) or to_upper(c) is
        // to_upper(ch), and the ASCII code points sharing a lower L are L and
        // to_upper(L), those sharing an upper U are U and to_lower(U). That
        // is four marks, and it is why (?i)zyzykot still costs 585 ns to
        // compile rather than the 880 the sweep cost.
        //
        // Above U+007F the orbits cannot be listed cheaply, so a code point
        // whose class reaches out of ASCII contributes every lead byte, which
        // is what the class path already does for [k] under (?i). Which ASCII
        // code points those are is read off the case tables rather than
        // written out here, so a regenerated table brings its own answer:
        // exactly four of them (k K s S). A pattern naming none of the four
        // keeps the narrow set it had — (?i)zyzykot still begins with two
        // bytes and not with half of them.
        constexpr void _add_fold_class(char32_t ch) noexcept {
            char32_t lo = unicode::to_lower(ch);
            char32_t up = unicode::to_upper(ch);
            if (lo < 128) {
                _add_first(lo);
                _add_first(unicode::to_upper(lo));
            }
            if (up < 128) {
                _add_first(up);
                _add_first(unicode::to_lower(up));
            }
            const bool outside = ch >= 128 || ((AsciiFoldsOutside[ch >> 6] >> (ch & 63)) & 1);
            if (outside) {
                _out.first[2] = ~uint64_t(0);
                _out.first[3] = ~uint64_t(0);
            }
        }

        RegexTree& _tree;
        Program& _out;
        size_t _limit;
        size_t _step_limit;
        RegexFault _fault = RegexFault::none;
        size_t _turns = 0;
        size_t _visits = 0;
        size_t _flatten_work = 0;
    };
}
