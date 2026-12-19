//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/utf8.h>
#include <sgcl/txt/detail/lent.h>
#include <sgcl/txt/detail/regex_ast.h>
#include <sgcl/txt/detail/regex_program.h>

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string_view>

// Pike's machine: the program of regex_program.h run over the text with
// every alternative alive at once, in one pass, left to right.
//
// The list of threads is the whole idea. At a position in the text the
// machine holds the set of instructions some alternative could be at; it
// reads one code point, and each thread either dies or joins the list for
// the next position. A thread that reaches an instruction another thread
// has already reached at this position is dropped, since from there on
// the two are the same — and that one line is what turns the exponential
// search of a backtracking engine into a walk. The list can hold no more
// entries than the program has instructions, so a position costs at most
// the length of the program and the whole match costs that times the
// length of the text. There is no pattern that costs more; that is the
// property the engine is for.
//
// The order of the list is the other half. Threads are added in the order
// a backtracking engine would have tried them — the first branch of an
// alternation before the second, the body of a greedy repetition before
// leaving it — so the first thread to reach `match` is the one such an
// engine would have returned, and every thread behind it in the list can
// be dropped on the spot. That is what makes the answers the same as
// Perl's and Python's without their cost: leftmost-first, not the
// leftmost-longest of POSIX.
//
// Everything the machine needs is carved out of one block: the visit
// stamps, the two thread lists with their group positions, the stack of
// the walk over what consumes nothing, and the slots being written. The
// sizes all follow from the program and are known before the first code
// point is read, so a search allocates once rather than five times, and a
// matcher kept across several searches — which is what a loop over the
// occurrences, replace and split all do — allocates once for all of them.
// The lists are the exception: they start small and a search that keeps
// more threads alive than they hold moves them out to blocks of their own.
namespace sgcl::inline v1::txt::detail {
    inline constexpr size_t NoPos = size_t(-1);

    // What asks a matcher for a block the thread lends
    struct LentBlock {};

    class Matcher {
    public:
        // `stamp` is where the visit marks start counting. Nothing but the
        // test that has to reach the wrap of a 32-bit counter without two
        // billion positions of text ever passes it.
        SGCL_INLINE_HOT Matcher(const KeptProgram& p, std::string_view text, size_t ncap, uint32_t stamp = 0) noexcept
        : Matcher(p, text, ncap, stamp, false) {
        }

        // The same machine on a block the thread lends rather than one
        // of its own, which was a malloc and a free on every contains,
        // find, replace and split. Only for a matcher made and dropped
        // within one call: the one regex_matches keeps lives in an
        // iterator that may outlast the call or die on another thread,
        // and a lent slot goes back to the thread that took it.
        SGCL_INLINE_HOT Matcher(LentBlock, const KeptProgram& p, std::string_view text, size_t ncap) noexcept
        : Matcher(p, text, ncap, 0, true) {
        }

        // The raw words into the program's blocks nulled by volatile stores
        // (RULES 3.5): a dead machine's words, left in its frame or in the
        // plain block an iterator keeps it in, would otherwise read as
        // addresses into the blocks for as long as they lie there
        SGCL_INLINE_HOT ~Matcher() noexcept {
            *(const Inst* volatile*)&_code = nullptr;
            *(const KeptClass* volatile*)&_classes = nullptr;
            *(const ClassItem* volatile*)&_items = nullptr;
        }

    private:
        SGCL_API Matcher(const KeptProgram& p, std::string_view text, size_t ncap, uint32_t stamp, bool lend,
                         size_t slot_lo = 0) noexcept;

    public:
        // The first match at or after `from`, leftmost and then by the
        // priority of the branches. The slots — the whole match in 0 and
        // 1, then two to a group — come back in `caps`, NoPos where a
        // group took no part in the match.
        //
        // `whole` asks a different question: whether the text from `from`
        // to its end is a match, all of it. It is not find() with the
        // ends compared afterwards — the machine would have stopped at
        // the first match a backtracking engine would have preferred,
        // which may be shorter — so instead a thread that reaches `match`
        // anywhere but at the end of the text is simply not one.
        //
        // The threads' group positions are held within a budget, max(1 MiB,
        // 64 bytes a byte of the text and an instruction of the program):
        // a search whose lists would pass it (many groups, many threads
        // alive) finds the match's ends first with no groups, then the
        // groups from the match's start in as many passes as the budget
        // asks, each carrying some of them. The winning thread is the same
        // whatever groups are carried, so the answer is too.
        SGCL_API bool run(size_t from, size_t* caps, bool whole = false) noexcept;

        // Whether a search went past the budget and this matcher now
        // searches in passes. Nothing but the tests asks it.
        SGCL_INLINE_HOT bool staged() const noexcept {
            return _staged;
        }

        // How many threads the longer of the two lists has room for. Nothing
        // but the test that holds the lists to what a search reaches asks it.
        SGCL_INLINE_HOT size_t list_rows() const noexcept {
            return _clist.rows > _nlist.rows ? _clist.rows : _nlist.rows;
        }

        // The searches that follow count their steps (steps()), and stop,
        // with no match, once the steps pass `cap`: checked a position, so a
        // search goes past it by one position's work at most (the program's
        // instructions and the threads of one list); whether one stopped so,
        // cut(). A search not asked to count is compiled without the
        // counting (_search<false>): it costs nothing there
        SGCL_INLINE_HOT void count_steps(uint64_t cap) noexcept {
            _counted = true;
            _work_cap = cap;
        }

        // The steps the counted searches took, summed: each instruction _add
        // stands on (stamped at a position), each thread a position steps,
        // and above ASCII a class's items asked, five times under the fold
        // (what Program::work counts at most a code point). The scans that
        // skip to where a match may begin are not steps. What a caller
        // budgeting runs over texts charges (RegexAccess::contains, DESIGN
        // 955)
        SGCL_INLINE_HOT uint64_t steps() const noexcept {
            return _work;
        }

        SGCL_INLINE_HOT bool cut() const noexcept {
            return _cut;
        }

    private:
        struct thread_list {
            // empty until the list has outgrown the rows it was given in
            // the matcher's block
            std::unique_ptr<uint64_t[]> block;
            uint32_t* pc = nullptr;
            size_t* caps = nullptr;
            size_t size = 0;
            size_t rows = 0;      // threads there is room for
            uint32_t stamp = 0;
        };

        // One item of the walk over what consumes nothing. `undo` is how
        // a `save` is taken back when the walk leaves the branch it was
        // written in: the recursion this replaces would have done it by
        // returning, and a stack deep enough for the longest program the
        // engine allows is not one to put on the machine's.
        struct step {
            size_t old = 0;
            uint32_t pc = 0;
            uint32_t slot = 0;   // an undo's slot with Undo set; 0 for an instruction
        };
        static constexpr uint32_t Undo = uint32_t(1) << 31;
        static_assert(sizeof(step) == 16, "a step is two words");

        static constexpr size_t _stack_words = (sizeof(step) + 7) / 8;

        SGCL_API void _clear_gen() noexcept;

        // Where a list starts. Sixteen covers every pattern of the module's
        // benchmark — the widest of them reaches 16 — and a list can never
        // want more rows than Program::listed, so a small program asks for
        // no more than it could use.
        SGCL_INLINE_HOT size_t _start_rows() const noexcept {
            size_t want = _p.listed < 16 ? size_t(_p.listed) : size_t(16);
            return want ? want : 1;
        }

        // All the rows a list can ever want, Program::listed, carrying over
        // the ones already there — so a list moves once and never again.
        //
        // Doubling was tried first and measured worse. The pattern of 250
        // groups over "hello" followed by two thousand b's keeps some two
        // thousand threads alive; with the lists sized by listed it peaked
        // at 21.7 MB resident, and doubling took it to 53.5 MB and 7% more
        // time, because every generation is written whole as it is copied
        // and the allocator keeps the freed large blocks resident for reuse.
        // Uncapped it was worse again: 32768 rows where 18251 is the most
        // there can be. A block of listed rows costs nothing for the rows
        // nobody writes — for_overwrite leaves them untouched — so a search
        // that fills its lists pays what it always did, 21.9 MB and level in
        // time, and one that stays within its first rows, which is nearly
        // every search there is, no longer asks for the product at all.
        //
        // The group slots come first so that they keep the alignment of a
        // size_t without a word being wasted on it.
        SGCL_API void _grow(thread_list& list) noexcept;

        // One search, the slots [_slot_lo, _slot_lo + _ncap) carried; -1
        // when the lists would pass the budget. Inlined into run (the
        // library's alone: src/txt/detail/regex_vm.cpp defines it)
        template<bool Counted>
        SGCL_INLINE_HOT int _search(size_t from, size_t* caps, bool whole, bool anchored) noexcept;

        // _search, counted or not as count_steps() asked (src/txt/detail/regex_vm.cpp)
        SGCL_INLINE_HOT int _search_as_asked(size_t from, size_t* caps, bool whole, bool anchored) noexcept;

        // The search in passes (run)
        SGCL_API bool _search_staged(size_t from, size_t* caps, bool whole) noexcept;

        // The next visit stamp, which is where a 32-bit counter has to be
        // told what to do when it runs out.
        //
        // _gen holds zero for an instruction nobody has stood on yet, and
        // _add drops a thread whose instruction already carries this list's
        // stamp — so the moment the counter came back round to zero, every
        // instruction not yet visited read as "already here at this position"
        // and was dropped. The matcher is kept for a whole walk, and the
        // counter climbs once per run() and once per position, so all() over
        // a couple of gigabytes reached it; matches simply stopped being
        // found, with nothing said. Clearing the marks and starting again at
        // one costs a compare per position and a sweep of the program once
        // every four billion stamps, which is nothing, and there is then no
        // stamp any mark can collide with.
        SGCL_INLINE_HOT uint32_t _next_stamp() noexcept {
            if (++_stamp == 0) [[unlikely]] {
                _clear_gen();
                _stamp = 1;
            }
            return _stamp;
        }

        // Everything reachable from pc without reading a code point, in
        // the order a backtracking engine would have tried it, with the
        // group positions written down on the way. An instruction already
        // in this list is skipped, which both keeps the list short and
        // makes a loop over something that matches nothing terminate.
        // Inline into the search, its one user (src/txt/detail/regex_vm.cpp,
        // where it is defined): it runs for every thread at every position,
        // and as a call it cost regex all 4 % and line 3.6 % against the
        // base, where it was a member defined in the class
        template<bool Counted>
        SGCL_INLINE_HOT void _add(thread_list& list, uint32_t pc, size_t pos) noexcept;

        SGCL_API bool _holds(AssertionKind kind, size_t pos) const noexcept;

        // A word boundary is where a word character stands on one side
        // and something else on the other, the edges of the text
        // counting as something else. A code point, not a byte: the "ż"
        // of "mężczyzna" is a letter and no boundary falls inside it.
        //
        // Not the boundaries of UAX #29, which segment.h has and which
        // this could have called. They answer a different question. The
        // annex divides a text into words *and the pieces between them*,
        // so it breaks between two commas and between a space and a full
        // stop; \b is asked whether a match may begin here, and every
        // engine draws it around \w. A \b that held between two commas
        // would surprise every reader of a pattern. The annex is the
        // right answer to words(); this is the right answer to \b.
        SGCL_INLINE_HOT bool _word_edge(size_t pos) const noexcept {
            bool before = pos > 0 && is_word_point(utf8::decode_last(_text, pos).first);
            bool after = pos < _text.size() && is_word_point(utf8::decode(_text, pos).first);
            return before != after;
        }

        // The program a compiled regex keeps, and its blocks read through raw
        // pointers for the length of the matcher: the instructions per code
        // point, the classes and their items at a class instruction. Their
        // owner is the regex's state, which the caller holds for the whole
        // use (the regex for a call, the iterator's _state for its machine;
        // RULES 3.5, an array stepped through)
        const KeptProgram& _p;
        const Inst* _code;
        const KeptClass* _classes;
        const ClassItem* _items;
        std::string_view _text;
        size_t _ncap;
        size_t _slot_lo = 0;      // the first slot carried: a save of slot x lands at x - _slot_lo
        size_t _insts;
        size_t _budget_words = 0; // the lists' words at the most (run)
        size_t _most_rows = 0;    // the most threads a list held
        bool _over = false;       // a list wanted more than the budget
        bool _staged = false;
        bool _counted = false;    // count_steps
        bool _cut = false;        // stopped past _work_cap
        uint64_t _work = 0;       // the steps taken (steps())
        uint64_t _work_cap = UINT64_MAX;
        uint32_t _stamp = 0;
        size_t _literal_from = 0;
        size_t _literal_at = NoPos;
        bool _literal_known = false;
        std::unique_ptr<uint64_t[]> _block;
        optional<Lent<ScratchVector<uint64_t>>> _lent;
        uint32_t* _gen = nullptr;
        size_t* _scratch = nullptr;
        step* _stack = nullptr;
        thread_list _clist;
        thread_list _nlist;
        struct carved {
            uint32_t* pc = nullptr;
            size_t* caps = nullptr;
            size_t rows = 0;
        };
        carved _first[2];         // the lists as the block carved them, before any grew
    };
}
