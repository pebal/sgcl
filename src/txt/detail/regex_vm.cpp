//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/txt/detail/regex_vm.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/detail/os.h>
#include <sgcl/core/unicode.h>
#include <sgcl/core/utf8.h>
#include <sgcl/txt/detail/lent.h>
#include <sgcl/txt/detail/regex_ast.h>
#include <sgcl/txt/detail/regex_program.h>
#include <sgcl/txt/detail/regex_vm.h>
#include <src/core/detail/text_simd.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string_view>
#include <utility>

namespace sgcl::inline v1::txt::detail {
    namespace {
        // The next occurrence of the run every match contains: sixteen
        // starting places a step (the shared block filter), the skip table
        // for the tail and for runs past its length. Out of line: inline,
        // the filter's loop in the search's own frame cost the search of a
        // one-byte run (a memchr) 6 % (bench_regex find)
        SGCL_NOINLINE size_t find_required_block(const KeptProgram& p, std::string_view required, std::string_view text,
                                                 size_t from) noexcept {
            size_t at = sgcl::detail::text_simd::block_find(text, required, from);
            return at != std::string_view::npos ? at : p.required_skip.find(text, required, from);
        }

        SGCL_INLINE_HOT size_t find_required(const KeptProgram& p, std::string_view required, std::string_view text,
                                             size_t from) noexcept {
            if (required.size() < 2) {
                return p.required_skip.find(text, required, from);   // one byte: memchr
            }
            return find_required_block(p, required, text, from);
        }
    }

    Matcher::Matcher(const KeptProgram& p, std::string_view text, size_t ncap, uint32_t stamp, bool lend, size_t slot_lo) noexcept
    : _p(p)
    , _code(p.insts.data())
    , _classes(p.classes.data())
    , _items(p.items.data())
    , _text(text)
    , _ncap(ncap)
    , _slot_lo(slot_lo)
    , _insts(p.insts.size())
    , _stamp(stamp) {
        // the lists' budget: 1 MiB, or 64 bytes a byte of a longer text
        _budget_words = std::max<size_t>(size_t(1) << 20, 64 * text.size()) / 8;
        // in words of eight bytes, every piece aligned by being a
        // whole number of them
        size_t stamps = (_insts + 1) / 2;
        // Every instruction is taken off the stack at most once, and
        // only a split or a save puts more back than it took (one
        // more): Program::walk, the one it starts with and one for each
        size_t stack = _stack_words * (size_t(p.walk) + 2);
        // The two lists are the one piece whose size is not the program's.
        // Program::listed is what a list COULD reach, and sizing the rows
        // by it multiplied the program by 2*(groups+1) words a row: 146
        // MB for a pattern of 250 groups spelled out to 19003
        // instructions, asked for by every find() over five bytes. What a
        // list reaches is another number — the instructions reachable at
        // one position without reading a code point, which for nearly
        // every pattern is a handful: over the module's own benchmark the
        // widest was 16 rows, the rest between 1 and 5. So the lists
        // start at that many rows, carved out of the same block so that
        // a short search still allocates once, and a list that runs out
        // moves to a block of its own of Program::listed rows — see
        // _grow for why all of them at once.
        size_t rows = _start_rows();
        size_t caps = rows * _ncap;
        size_t pcs = (rows + 1) / 2;
        // for_overwrite, because make_unique would zero the whole block
        // and only the stamps need it: the stack, the slots being
        // written and both lists are written before they are read, the
        // lists only ever below the size each one carries. A lent block
        // is the room reserve() leaves, which is not zeroed either; its
        // size stays nought, so nothing reads it as elements.
        size_t words = stamps + _ncap + stack + 2 * (caps + pcs);
        uint64_t* at;
        if (lend) {
            ScratchVector<uint64_t>& block = *_lent.emplace();
            block.reserve(words);
            at = block.data();
        } else {
            _block = std::make_unique_for_overwrite<uint64_t[]>(words);
            at = _block.get();
        }
        _gen = reinterpret_cast<uint32_t*>(at);
        at += stamps;
        _scratch = reinterpret_cast<size_t*>(at);
        at += _ncap;
        _stack = reinterpret_cast<step*>(at);
        at += stack;
        for (thread_list* list : {&_clist, &_nlist}) {
            list->caps = reinterpret_cast<size_t*>(at);
            at += caps;
            list->pc = reinterpret_cast<uint32_t*>(at);
            at += pcs;
            list->rows = rows;
        }
        _first[0] = carved{_clist.pc, _clist.caps, _clist.rows};
        _first[1] = carved{_nlist.pc, _nlist.caps, _nlist.rows};
        _clear_gen();
    }
}

namespace sgcl::inline v1::txt::detail {
    int Matcher::_search_as_asked(size_t from, size_t* caps, bool whole, bool anchored) noexcept {
        return _counted ? _search<true>(from, caps, whole, anchored) : _search<false>(from, caps, whole, anchored);
    }

    bool Matcher::run(size_t from, size_t* caps, bool whole) noexcept {
        if (!_staged) {
            int r = _search_as_asked(from, caps, whole, _p.anchored || whole);
            if (r >= 0) {
                return r != 0;
            }
            // the lists would pass the budget: what they took given back,
            // and this search and every later one in passes
            _staged = true;
            for (int k = 0; k < 2; ++k) {
                thread_list& list = k ? _nlist : _clist;
                list.block.reset();
                list.pc = _first[k].pc;
                list.caps = _first[k].caps;
                list.rows = _first[k].rows;
                list.size = 0;
            }
        }
        return _search_staged(from, caps, whole);
    }

    bool Matcher::_search_staged(size_t from, size_t* caps, bool whole) noexcept {
        // the match's two ends, no group carried: two slots a thread, which
        // the budget always holds (64 bytes an instruction, a list at most
        // one thread an instruction)
        size_t ends[2];
        Matcher bounds(_p, _text, 2, 0, true);   // the stamps and the stack on a block the thread lends, as the caller's
        // never past the budget's reach: a thread an instruction at the
        // most, MaxRegexInsts of them, 20 bytes a row in each list and the
        // old rows of one at its growth, 1.2 MB whatever the input
        bounds._budget_words = SIZE_MAX;
        bounds._counted = _counted;
        bounds._work_cap = _work_cap > _work ? _work_cap - _work : 0;   // the steps left, the passes' summed into this one's
        const int found = bounds._search_as_asked(from, ends, whole, _p.anchored || whole);
        _work += bounds._work;
        if (bounds._cut) {
            _cut = true;
            return false;
        }
        if (found != 1) {
            return false;
        }
        caps[0] = ends[0];
        caps[1] = ends[1];
        if (_ncap <= 2) {
            return true;
        }
        // the groups from the match's start: the threads of one start are
        // a part of those the first pass held, so a pass carries as many
        // slots (a whole number of groups) as the budget gives that many
        // rows
        const size_t rows = std::max<size_t>(bounds._most_rows, 1);
        size_t per = _budget_words / (3 * rows);
        per = per > 2 ? per - 1 : 2;   // a row's pc: half a word, rounded up
        per &= ~size_t(1);
        std::unique_ptr<size_t[]> part = std::make_unique_for_overwrite<size_t[]>(std::min(per, _ncap));
        for (size_t lo = 2; lo < _ncap; lo += per) {
            const size_t n = std::min(per, _ncap - lo);
            Matcher pass(_p, _text, n, 0, true, lo);
            pass._budget_words = 3 * (n + 1) * rows;   // its lists grow to `rows` at the most, never past
            pass._counted = _counted;
            pass._work_cap = _work_cap > _work ? _work_cap - _work : 0;
            const int again = pass._search_as_asked(ends[0], part.get(), whole, true);
            _work += pass._work;
            if (pass._cut) {
                _cut = true;
                return false;
            }
            if (again != 1) {
                return false;   // not reached: the same thread wins, with no more rows
            }
            for (size_t k = 0; k < n; ++k) {
                caps[lo + k] = part[k];
            }
        }
        return true;
    }

    template<bool Counted>
    int Matcher::_search(size_t from, size_t* caps, bool whole, bool anchored) noexcept {
        bool matched = false;
        _over = false;
        const std::string_view required = _p.required.as_string_view();   // a search's, read once
        // A run of bytes every match must contain, and no such run
        // in the text: there is nothing to find and no reason to
        // start the machine at all. Remembered rather than asked
        // again, because a walk over the occurrences calls this from
        // one position after another and a fresh search from each
        // would make the whole walk cost the square of the text.
        if (!required.empty()) {
            if (!_literal_known || from < _literal_from || from > _literal_at) {
                _literal_at = find_required(_p, required, _text, from);
                _literal_from = from;
                _literal_known = true;
            }
            if (_literal_at == NoPos) {
                return false;
            }
        }
        _clist.size = 0;
        _clist.stamp = _next_stamp();
        size_t pos = from;
        for (;;) {
            if (!_clist.size) {
                if (matched) {
                    break;
                }
                if (anchored && pos != from) {
                    break;
                }
                const size_t was = pos;
                // Nothing is alive, so no position before the next
                // byte a match could begin with is worth a step.
                // This is where the time of a search that finds
                // nothing goes, and skipping it is most of what
                // makes such a search quick.
                if (!anchored && _p.required_at_start) {
                    // Every match begins with those bytes, so the
                    // next place one could begin is the next place
                    // they stand — found by the same skip table
                    // txt::searcher uses, in about a step for every
                    // byte of the run rather than one for every byte
                    // of the text
                    pos = find_required(_p, required, _text, pos);
                    if (pos == NoPos) {
                        break;
                    }
                } else if (!anchored && _p.first_known) {
                    // sixteen bytes a step through the set's nibble tables;
                    // the byte at pos asked first, as where the set is most
                    // bytes (\w over prose) the next one is a start as a rule
                    if (pos < _text.size() && !_p.may_begin_with(uint8_t(_text[pos]))) {
                        const char* t = _text.data();
                        pos = size_t(sgcl::detail::text_simd::find_in_nibbles(t + pos, t + _text.size(), _p.first_low,
                                                                             _p.first_high, _p.first, _p.first_nibbles) - t);
                    }
                }
                // Moved on, the marks of the instructions visited at
                // the old place are not this one's: "a?\bb" over
                // "ax b" took 'a', found no boundary after it, skipped
                // to the 'b' and passed the \b there over as visited
                // already, so the match was missed
                if (pos != was) {
                    _clist.stamp = _next_stamp();
                }
            }
            if (!matched && (!anchored || pos == from)) {
                for (size_t k = 0; k < _ncap; ++k) {
                    _scratch[k] = NoPos;
                }
                _add<Counted>(_clist, _p.start, pos);
                if (_over) [[unlikely]] {
                    return -1;
                }
                // the most a list held, once a step rather than in _add for
                // every thread (a list only grows within a step)
                _most_rows = _clist.size > _most_rows ? _clist.size : _most_rows;
            }
            if (!_clist.size && pos >= _text.size()) {
                break;
            }
            char32_t c = 0;
            size_t width = 1;
            if (pos < _text.size()) {
                auto decoded = utf8::decode(_text, pos);
                c = decoded.first;
                width = decoded.second;
            }
            _nlist.size = 0;
            _nlist.stamp = _next_stamp();
            size_t live = _clist.size;
            // the steps: the threads stepped here, the instructions the
            // walks above stood on already counted; past the cap the search
            // stops with no match (cap_steps), checked once a position
            if constexpr (Counted) {
                _work += live;
                if (_work > _work_cap) [[unlikely]] {
                    _cut = true;
                    return 0;
                }
            }
            for (size_t t = 0; t < live; ++t) {
                uint32_t pc = _clist.pc[t];
                const Inst& i = _code[pc];
                if (i.op == Opcode::match) {
                    if (whole && pos != _text.size()) {
                        continue;
                    }
                    matched = true;
                    const size_t* held = _clist.caps + t * _ncap;
                    for (size_t k = 0; k < _ncap; ++k) {
                        caps[k] = held[k];
                    }
                    // every thread after this one carries a branch
                    // the writer of the pattern put second
                    break;
                }
                bool go = false;
                if (pos < _text.size()) {
                    switch (i.op) {
                    case Opcode::literal:
                        go = i.fold ? unicode::equal_fold(c, i.ch) : c == i.ch;
                        break;
                    case Opcode::klass: {
                        const KeptClass& k = _classes[i.x];
                        go = k.holds(c, _items);
                        if constexpr (Counted) {
                            if (c >= 128) {
                                _work += k.count * (k.fold ? 5 : 1);   // slow_holds asks every item (Program::work)
                            }
                        }
                        break;
                    }
                    case Opcode::any:
                        go = i.newline || c != U'\n';
                        break;
                    default:
                        break;
                    }
                }
                if (go) {
                    const size_t* held = _clist.caps + t * _ncap;
                    for (size_t k = 0; k < _ncap; ++k) {
                        _scratch[k] = held[k];
                    }
                    _add<Counted>(_nlist, pc + 1, pos + width);
                }
            }
            _most_rows = _nlist.size > _most_rows ? _nlist.size : _most_rows;
            std::swap(_clist, _nlist);
            if (_over) [[unlikely]] {
                return -1;
            }
            if (pos >= _text.size()) {
                break;
            }
            pos += width;
        }
        return matched ? 1 : 0;
    }

    template<bool Counted>
    void Matcher::_add(thread_list& list, uint32_t pc, size_t pos) noexcept {
        size_t top = 0;
        [[maybe_unused]] uint64_t stood = 0;   // the instructions stood on, a step each (steps())
        _stack[top++] = step{0, pc, 0};
        while (top) {
            step e = _stack[--top];
            if (e.slot) {
                _scratch[e.slot & ~Undo] = e.old;
                continue;
            }
            if (e.pc >= _insts || _gen[e.pc] == list.stamp) {
                continue;
            }
            _gen[e.pc] = list.stamp;
            if constexpr (Counted) {
                ++stood;
            }
            const Inst& i = _code[e.pc];
            switch (i.op) {
            case Opcode::jump:
                _stack[top++] = step{0, i.x, 0};
                break;
            case Opcode::split:
                // y goes on first so that x comes off first: that
                // order is the whole of the leftmost-first rule
                _stack[top++] = step{0, i.y, 0};
                _stack[top++] = step{0, i.x, 0};
                break;
            case Opcode::save:
                if (size_t slot = size_t(i.x) - _slot_lo; slot < _ncap) {
                    _stack[top++] = step{_scratch[slot], 0, uint32_t(slot) | Undo};
                    _scratch[slot] = pos;
                }
                _stack[top++] = step{0, e.pc + 1, 0};
                break;
            case Opcode::check:
                if (_holds(i.assertion, pos)) {
                    _stack[top++] = step{0, e.pc + 1, 0};
                }
                break;
            default:
                if (list.size == list.rows) [[unlikely]] {
                    _grow(list);
                    if (_over) {
                        if constexpr (Counted) {
                            _work += stood;
                        }
                        return;
                    }
                }
                list.pc[list.size] = e.pc;
                for (size_t k = 0; k < _ncap; ++k) {
                    list.caps[list.size * _ncap + k] = _scratch[k];
                }
                ++list.size;
                break;
            }
        }
        if constexpr (Counted) {
            _work += stood;
        }
    }

    bool Matcher::_holds(AssertionKind kind, size_t pos) const noexcept {
        switch (kind) {
        case AssertionKind::begin_text:
            return pos == 0;
        case AssertionKind::end_text:
            return pos == _text.size();
        case AssertionKind::begin_line:
            return pos == 0 || _text[pos - 1] == '\n';
        case AssertionKind::end_line:
            return pos == _text.size() || _text[pos] == '\n';
        case AssertionKind::word:
            return _word_edge(pos);
        case AssertionKind::not_word:
            return !_word_edge(pos);
        }
        return false;
    }
}

namespace sgcl::inline v1::txt::detail {
    void Matcher::_clear_gen() noexcept {
        for (size_t i = 0; i < _insts; ++i) {
            _gen[i] = 0;
        }
    }

    void Matcher::_grow(thread_list& list) noexcept {
        // twice the rows, up to what the program can fill and what the
        // budget holds for both lists (close-txt T11: all of Program::listed
        // at once was 146 MB of rows for 250 groups over 305 bytes)
        // both lists and the old rows of the one growing within the budget:
        // three times what each may hold at the most
        const size_t row_words = _ncap + 1;   // the slots and the pc, rounded up
        const size_t allowed = _budget_words / (3 * row_words);
        size_t want = std::min<size_t>(std::min<size_t>(size_t(_p.listed), 2 * list.rows), allowed);
        if (want <= list.rows) {
            _over = true;
            return;
        }
        size_t caps = want * _ncap;
        size_t pcs = (want + 1) / 2;
        auto block = std::make_unique_for_overwrite<uint64_t[]>(caps + pcs);
        size_t* new_caps = reinterpret_cast<size_t*>(block.get());
        uint32_t* new_pc = reinterpret_cast<uint32_t*>(block.get() + caps);
        for (size_t i = 0; i < list.size; ++i) {
            new_pc[i] = list.pc[i];
        }
        for (size_t i = 0; i < list.size * _ncap; ++i) {
            new_caps[i] = list.caps[i];
        }
        list.block = std::move(block);
        list.caps = new_caps;
        list.pc = new_pc;
        list.rows = want;
    }
}
