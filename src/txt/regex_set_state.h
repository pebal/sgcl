//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): the state of the types of
// sgcl/txt/regex_set.h, which the programs see declared only (DESIGN 571
// point 2; tools/move_bodies.py, HIDDEN)
#include <sgcl/core/detail/os.h>
#include <sgcl/core/string.h>
#include <sgcl/core/unicode.h>
#include <sgcl/core/utf8.h>
#include <sgcl/core/vector.h>
#include <sgcl/txt/detail/regex_ast.h>
#include <sgcl/txt/detail/regex_program.h>
#include <sgcl/txt/detail/regex_vm.h>
#include <sgcl/txt/regex_set.h>

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string_view>
#include <utility>
#include <vector>

namespace sgcl::inline v1::txt {
    namespace detail {
        struct RegexSetState {
            // the joined program in managed memory, as a regex keeps its own
            // (KeptProgram; DESIGN 1378): up to compile's Budget, 16 x
            // MaxRegexInsts = 320 000 instructions' worth, about 5.1 MB a set
            // from text, counted by the collector's trigger
            KeptProgram prog;                   // a match instruction's x is its pattern
            vector<string> patterns;
            vector<SetPattern> parts;
            vector<uint32_t> owner;             // the pattern each instruction is of
        };

        // The machine of a set: Pike's, with no slots and no order between
        // threads, walking the whole text. A pattern whose required run of
        // bytes is not in the text is dead before the walk starts; a match
        // marks its pattern, whose threads then stop, and the walk stops
        // when every pattern is marked or dead
        class SetMatcher {
        public:
            SetMatcher(const RegexSetState& s, std::string_view text) noexcept;

            // The raw words into the joined program's blocks nulled by
            // volatile stores (RULES 3.5), as Matcher's
            ~SetMatcher() noexcept {
                *(const Inst* volatile*)&_code = nullptr;
                *(const KeptClass* volatile*)&_classes = nullptr;
                *(const ClassItem* volatile*)&_items = nullptr;
            }

            // The patterns that match, as a mask of words; `stop_at_one`
            // ends the walk at the first
            void run(std::vector<uint64_t>& found, size_t patterns, bool stop_at_one) noexcept {
                // the blocks' words read once for the walk, kept in registers
                // across the loop's stores into the lists
                const Inst* const code = _code;
                const KeptClass* const classes = _classes;
                const ClassItem* const items = _items;
                found.assign((patterns + 63) / 64, 0);
                // done: matched or dead, a mask beside found
                std::vector<uint64_t> done((patterns + 63) / 64, 0);
                std::vector<uint32_t> anywhere, first;   // the starts of the live patterns
                size_t left = 0;
                bool first_known = true;
                for (size_t k = 0; k < patterns; ++k) {
                    const SetPattern& part = _s.parts[k];
                    if (!part.required.empty() && part.required_skip.find(_text, part.required.as_string_view(), 0) == NoPos) {
                        done[k >> 6] |= uint64_t(1) << (k & 63);
                        continue;
                    }
                    ++left;
                    first.push_back(part.start);
                    if (!part.anchored) {
                        anywhere.push_back(part.start);
                        first_known &= part.first_known;
                        for (int w = 0; w < 4; ++w) {
                            _first[w] |= part.first[w];
                        }
                    }
                }
                if (!left) {
                    return;
                }
                auto is_done = [&](uint32_t k) { return (done[k >> 6] >> (k & 63)) & 1; };
                size_t csize = 0;
                size_t pos = 0;
                uint32_t stamp = _next();
                for (;;) {
                    if (pos == 0) {
                        for (uint32_t start : first) {
                            _add(_clist, csize, start, pos, stamp);
                        }
                    } else if (!anywhere.empty()) {
                        if (!csize && first_known) {
                            const size_t was = pos;
                            while (pos < _text.size() && !_may_begin(uint8_t(_text[pos]))) {
                                ++pos;
                            }
                            // the marks of the old place are not this one's
                            // (regex_vm.h: a \b passed over as visited)
                            if (pos != was) {
                                stamp = _next();
                            }
                        }
                        for (uint32_t start : anywhere) {
                            if (!is_done(_s.owner[start])) {
                                _add(_clist, csize, start, pos, stamp);
                            }
                        }
                    } else if (!csize) {
                        break;
                    }
                    char32_t c = 0;
                    size_t width = 1;
                    bool more = pos < _text.size();
                    if (more) {
                        auto decoded = utf8::decode(_text, pos);
                        c = decoded.first;
                        width = decoded.second;
                    }
                    size_t nsize = 0;
                    uint32_t next_stamp = _next();
                    for (size_t t = 0; t < csize; ++t) {
                        uint32_t pc = _clist[t];
                        const Inst& i = code[pc];
                        bool go = false;
                        switch (i.op) {
                        case Opcode::match:
                            if (!is_done(i.x)) {
                                found[i.x >> 6] |= uint64_t(1) << (i.x & 63);
                                done[i.x >> 6] |= uint64_t(1) << (i.x & 63);
                                if (--left == 0 || stop_at_one) {
                                    return;
                                }
                            }
                            continue;
                        case Opcode::literal:
                            go = more && (i.fold ? unicode::equal_fold(c, i.ch) : c == i.ch);
                            break;
                        case Opcode::klass:
                            go = more && classes[i.x].holds(c, items);
                            break;
                        case Opcode::any:
                            go = more && (i.newline || c != U'\n');
                            break;
                        default:
                            break;
                        }
                        if (go && !is_done(_s.owner[pc])) {
                            _add(_nlist, nsize, pc + 1, pos + width, next_stamp);
                        }
                    }
                    std::swap(_clist, _nlist);
                    csize = nsize;
                    stamp = next_stamp;
                    if (!more) {
                        break;
                    }
                    pos += width;
                }
            }

        private:
            SGCL_INLINE_HOT bool _may_begin(uint8_t b) const noexcept {
                return (_first[b >> 6] >> (b & 63)) & 1;
            }

            SGCL_INLINE_HOT uint32_t _next() noexcept {
                if (++_stamp == 0) [[unlikely]] {
                    for (size_t i = 0; i < _n; ++i) {
                        _gen[i] = 0;
                    }
                    _stamp = 1;
                }
                return _stamp;
            }

            // The threads pc leads to at pos without reading a code point,
            // each instruction once a step
            void _add(uint32_t* list, size_t& size, uint32_t pc, size_t pos, uint32_t stamp) noexcept {
                if (pc >= _n) {
                    return;
                }
                size_t top = 0;
                _stack[top++] = pc;
                while (top) {
                    uint32_t at = _stack[--top];
                    if (_gen[at] == stamp) {
                        continue;
                    }
                    _gen[at] = stamp;
                    const Inst& i = _code[at];
                    switch (i.op) {
                    case Opcode::jump:
                        _stack[top++] = i.x;
                        break;
                    case Opcode::split:
                        _stack[top++] = i.y;
                        _stack[top++] = i.x;
                        break;
                    case Opcode::save:
                        _stack[top++] = at + 1;
                        break;
                    case Opcode::check:
                        if (_holds(i.assertion, pos)) {
                            _stack[top++] = at + 1;
                        }
                        break;
                    default:
                        list[size++] = at;
                        break;
                    }
                }
            }

            bool _holds(AssertionKind kind, size_t pos) const noexcept {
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

            SGCL_INLINE_HOT bool _word_edge(size_t pos) const noexcept {
                bool before = pos > 0 && is_word_point(utf8::decode_last(_text, pos).first);
                bool after = pos < _text.size() && is_word_point(utf8::decode(_text, pos).first);
                return before != after;
            }

            const RegexSetState& _s;
            // the joined program's blocks, read through raw pointers for the
            // length of the walk; the set's state, which the caller holds,
            // keeps them (RULES 3.5, as Matcher's)
            const Inst* _code;
            const KeptClass* _classes;
            const ClassItem* _items;
            std::string_view _text;
            size_t _n;
            std::unique_ptr<uint32_t[]> _block;
            uint32_t* _gen = nullptr;
            uint32_t* _clist = nullptr;
            uint32_t* _nlist = nullptr;
            uint32_t* _stack = nullptr;
            uint32_t _stamp = 0;
            uint64_t _first[4] = {};
        };
    }
}
