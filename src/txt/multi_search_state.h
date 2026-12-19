//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): the search engine of
// sgcl/txt/multi_search.h (DESIGN 571 point 2)
#include <sgcl/core/detail/byte_class.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/string.h>
#include <sgcl/core/utf8.h>
#include <sgcl/core/vector.h>
#include <sgcl/txt/multi_search.h>
#include <src/core/detail/text_simd.h>

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <string_view>
#include <vector>

// The per-match lambdas of MultiSearch::_each inlined in optimized builds:
// in the library the compiler left them out of line, a call per byte with a
// match pending (regression analysis 2026-10-14, txt.multi.replace_*)
#if defined(NDEBUG) && (defined(__GNUC__) || defined(__clang__))
#define SGCL_TXT_LAMBDA_INLINE __attribute__((always_inline))
#else
#define SGCL_TXT_LAMBDA_INLINE
#endif

namespace sgcl::inline v1::txt {
    namespace detail {
        // The automaton (close-txt T6): states numbered breadth first, so
        // that the children of a state are a run of numbers, sorted by
        // class, and every state comes after its failure. The first `dense`
        // states have complete rows of next states (all of them when the
        // rows fit 128 KiB and 8 bytes a pattern byte: the search is
        // one load a byte); past them a state keeps its edges sparse (its
        // children's run, each child's class) and its failure, and a step
        // from it follows the failures down to a state that has the edge or
        // a dense row. Every row dense was 4 bytes a class a state: up to
        // 1 KB a pattern byte for patterns of every byte value.
        inline constexpr size_t DenseRowsFloor = size_t(128) << 10;   // the dense rows' bytes at the least
        inline constexpr size_t DenseRowsPerByte = 8;                 // and a pattern byte's

        // The automaton's tables in managed memory, as the state that holds
        // them (DESIGN 886): a searcher let go of keeps nothing the
        // collector's trigger does not count
        struct MultiSearchData {
            vector<string> patterns;
            vector<uint32_t> next;             // the dense rows, classes words each
            vector<uint32_t> output;           // a pattern, or NoOutput
            vector<uint32_t> link;             // a state with an output, or NoOutput
            vector<uint32_t> depth;            // the length of the text a state stands for
            vector<uint8_t> leaf;              // 1 for a state no pattern goes on from (a whole pattern's end)
            // the sparse states' (empty when every row is dense)
            vector<uint32_t> fail;
            vector<uint32_t> child_begin;      // states + 1: the children of s are [child_begin[s], child_begin[s + 1])
            vector<uint16_t> in_class;         // the class of the edge into a state
            uint16_t class_of[256] = {};       // 0 for a byte of no pattern, else its rank among the patterns' bytes
            uint32_t classes = 1;              // up to 257
            uint32_t dense = 0;                // the states with a row
            uint32_t states = 0;
            size_t longest = 0;
            bool has_empty = false;            // a pattern of no bytes, the first listed of them
            uint32_t empty = 0;
            bool prefer_longest = false;
            // the bytes that leave the root: one is searched for with
            // memchr, two or three with compares sixteen bytes a step, four
            // to eight through the class's nibble tables where it fits them
            uint8_t starts[3] = {};
            int start_count = 0;               // 0 to 3, or 4 for more
            sgcl::detail::ByteClass start_class;
            bool class_skips = false;          // four to eight start bytes, the class exact: skip() uses it
            bool single_bytes = false;         // every pattern one byte: a match is a step

            // The next state from s on a byte of class c
            SGCL_INLINE_HOT uint32_t step(uint32_t s, uint32_t c) const noexcept {
                while (s >= dense) {
                    const uint16_t* first = in_class.data() + child_begin[s];
                    const uint16_t* last = in_class.data() + child_begin[s + 1];
                    const uint16_t* at = std::lower_bound(first, last, uint16_t(c));
                    if (at != last && *at == c) {
                        return uint32_t(at - in_class.data());
                    }
                    s = fail[s];
                }
                return next[size_t(s) * classes + c];
            }
        };
    }
}

namespace sgcl::inline v1::txt {
    namespace detail {
        // The searches over one automaton and one text
        class MultiSearch {
        public:
            SGCL_INLINE_HOT MultiSearch(const MultiSearchData& d, std::string_view text) noexcept
            : _d(d)
            , _text(text) {
            }

            // The next byte at or after i that may start a match, or the end
            SGCL_INLINE_HOT size_t skip(size_t i) const noexcept {
                namespace ts = sgcl::detail::text_simd;
                if (_d.has_empty) {
                    return i;
                }
                const char* p = _text.data();
                size_t n = _text.size();
                if (_d.start_count == 0) {
                    return n;
                }
                if (_d.start_count == 1) {
                    const void* f = i < n ? std::memchr(p + i, _d.starts[0], n - i) : nullptr;
                    return f ? size_t(static_cast<const char*>(f) - p) : n;
                }
                if (_d.start_count >= 4) {
                    // the byte at i asked first: where the start bytes are
                    // many, the next one is a start as often as not; a class
                    // past the nibble tables or of more than eight bytes is
                    // the automaton's to step
                    if (!_d.class_skips || i >= n || _d.start_class.contains(uint8_t(p[i]))) {
                        return i;
                    }
                    return size_t(ts::find_in_class(p + i, p + n, _d.start_class) - p);
                }
                if (i >= n) {
                    return n;
                }
                // two or three bytes: three compares sixteen bytes a step
                uint8_t c = _d.start_count == 3 ? _d.starts[2] : _d.starts[1];
                return size_t(ts::find_first_of(p + i, p + n, ts::small_set(_d.starts[0], _d.starts[1], c)) - p);
            }

            // Whether skip() moves: false where every byte may start a match
            SGCL_INLINE_HOT bool skips() const noexcept {
                return !_d.has_empty && (_d.start_count < 4 || _d.class_skips);
            }

            // The leftmost occurrence starting at or after `from` (a start of
            // a code point, for an empty pattern), of those starting there the
            // first listed or the longest; false when there is none
            //
            // `empty_here` false: an empty pattern does not count at `from`
            // itself, only at the code points after it — the search that
            // follows an empty match there, which may still find a longer
            // one at the same place (Go's Replacer: the empty text, then
            // the others at the same byte)
            bool find(size_t from, literal_match& out, bool empty_here = true) const noexcept {
                size_t n = _text.size();
                if (from > n) {
                    return false;
                }
                const uint8_t* p = reinterpret_cast<const uint8_t*>(_text.data());
                if (_d.single_bytes) {
                    // a step is a match: the first byte of a pattern
                    for (size_t i = skip(from); i < n; ++i) {
                        uint32_t s = _d.next[_d.class_of[p[i]]];
                        if (s) {
                            out = literal_match{_d.output[s], i, i + 1};
                            return true;
                        }
                    }
                    return false;
                }
                return _d.dense == _d.states ? _find<false>(from, out, empty_here) : _find<true>(from, out, empty_here);
            }

            // Every occurrence from the start of the text, as find() gives
            // them one after another (each search from the end of the last;
            // after one of no bytes, the others at the same place and the
            // empty one a code point on), to emit(m) in order, in one pass
            // over the text (close-txt2): a search per match reread what
            // the one before it had read past its match, up to the longest
            // pattern's length, which an empty pattern beside a long one
            // made the whole run at every code point
            template<class Emit>
            void each(Emit&& emit) const {
                if (_d.single_bytes) {
                    // a step is a match: the first byte of a pattern. The
                    // tables read into locals once: emit may write anywhere
                    // (a string appended to), which made the compiler read
                    // them again at every byte (regression analysis
                    // 2026-10-14, txt.multi.replace_html)
                    const size_t n = _text.size();
                    const uint8_t* p = reinterpret_cast<const uint8_t*>(_text.data());
                    const uint16_t* class_of = _d.class_of;
                    const uint32_t* next = _d.next.data();
                    const uint32_t* output = _d.output.data();
                    const bool skips = this->skips();
                    size_t i = skips ? skip(0) : 0;
                    while (i < n) {
                        uint32_t s = next[class_of[p[i]]];
                        if (s) {
                            emit(literal_match{output[s], i, i + 1});
                        }
                        ++i;
                        if (skips) {
                            i = skip(i);
                        } else {
                            while (i < n && !next[class_of[p[i]]]) {
                                ++i;
                            }
                        }
                    }
                    return;
                }
                if (_d.dense == _d.states) {
                    _each<false>(emit);
                } else {
                    _each<true>(emit);
                }
            }

        private:
            // The occurrences found and not yet known to be final, in order
            // and apart: the first is what the search from the last emitted
            // match's end finds among those read so far, each next what the
            // search from the end of the one before it finds. Eight in the
            // object; more (an occurrence a byte inside a pattern still being
            // read: up to twice the longest pattern's length) in a vector
            class Pending {
            public:
                Pending() noexcept = default;
                Pending(const Pending&) = delete;
                Pending& operator=(const Pending&) = delete;

                bool empty() const noexcept {
                    return _head == _size;
                }

                size_t head() const noexcept {
                    return _head;
                }

                size_t size() const noexcept {
                    return _size;
                }

                literal_match& operator[](size_t i) noexcept {
                    return _at[i];
                }

                literal_match& back() noexcept {
                    return _at[_size - 1];
                }

                // The first at or after the head that begins at or after `begin`
                size_t lower_bound(size_t begin) const noexcept {
                    return size_t(std::lower_bound(_at + _head, _at + _size, begin,
                                                   [](const literal_match& m, size_t b) { return m.begin < b; }) -
                                  _at);
                }

                literal_match pop_front() noexcept {
                    literal_match m = _at[_head++];
                    if (_head == _size) {
                        _head = _size = 0;
                    }
                    return m;
                }

                // Those from `end` on dropped
                void truncate(size_t end) noexcept {
                    _size = end;
                    if (_head == _size) {
                        _head = _size = 0;
                    }
                }

                void push(const literal_match& m) {
                    if (_size == _capacity) {
                        _make_room();
                    }
                    _at[_size++] = m;
                }

            private:
                // Half of it or more taken out at the front: the rest moved
                // down; else twice the room (each entry moved O(1) times)
                void _make_room() {
                    size_t live = _size - _head;
                    if (_head >= _capacity / 2) {
                        for (size_t i = 0; i < live; ++i) {
                            _at[i] = _at[_head + i];
                        }
                    } else {
                        std::vector<literal_match> grown(_capacity * 2);
                        for (size_t i = 0; i < live; ++i) {
                            grown[i] = _at[_head + i];
                        }
                        _big.swap(grown);
                        _at = _big.data();
                        _capacity = _big.size();
                    }
                    _head = 0;
                    _size = live;
                }

                literal_match _small[8];
                std::vector<literal_match> _big;
                literal_match* _at = _small;
                size_t _capacity = 8;
                size_t _head = 0;
                size_t _size = 0;
            };

            // The walk of each(): the automaton reads every byte once, from
            // the start. An occurrence it reports (each is reported where it
            // ends) beginning at or after the last emitted one's end goes to
            // the pending one it competes with (the first beginning at or
            // after it, or the one after an empty one there, when it starts
            // within that one's search) and replaces it when it begins
            // earlier or as early and preferred: those after it are dropped,
            // as it ends where the walk is. The first pending one is final,
            // and emitted, once the state (the longest pattern start ending
            // here) begins after it: no occurrence still to come begins at
            // or before it. An empty pattern is pending at the start of each
            // search as soon as the walk reaches that place.
            template<bool Sparse, class Emit>
            void _each(Emit& emit) const {
                const size_t n = _text.size();
                const uint8_t* p = reinterpret_cast<const uint8_t*>(_text.data());
                const uint32_t classes = _d.classes;
                const uint32_t* next = _d.next.data();
                // the tables in locals, as on the single-byte road: emit
                // appends to a string, and the compiler read each table's
                // start from _d again after it (txt.multi.replace_vars)
                const uint16_t* class_of = _d.class_of;
                const uint32_t* output = _d.output.data();
                const uint32_t* link = _d.link.data();
                const uint32_t* depth = _d.depth.data();
                const uint8_t* leaf = _d.leaf.data();
                Pending pending;
                size_t from = 0;          // the end of the last emitted, where the next search starts
                bool empty_here = true;   // whether an empty pattern counts at `from` itself
                auto offer = [&](const literal_match& m) SGCL_TXT_LAMBDA_INLINE {
                    size_t j = pending.empty() || pending.back().begin < m.begin ? pending.size() : pending.lower_bound(m.begin);
                    for (;; ++j) {
                        if (j == pending.size()) {
                            if (m.begin >= (pending.empty() ? from : pending.back().end)) {
                                pending.push(m);
                            }
                            return;
                        }
                        if (m.begin < (j == pending.head() ? from : pending[j - 1].end)) {
                            return;   // inside the one before: it begins earlier
                        }
                        literal_match& q = pending[j];
                        if (_better(m.begin, m.end, uint32_t(m.pattern), q.begin, q.end, uint32_t(q.pattern))) {
                            q = m;
                            pending.truncate(j + 1);
                            return;
                        }
                        if (m.begin < q.end) {
                            return;
                        }
                        // q is empty, where m begins: m may be the search after it
                    }
                };
                // the empty pattern pending at the start of each search the
                // walk has reached (`t`): at it, or after one of no bytes at
                // the next code point
                auto empties = [&](size_t t) {
                    for (;;) {
                        size_t at = pending.empty() ? from : pending.back().end;
                        bool here = pending.empty() ? empty_here : pending.back().begin != pending.back().end;
                        if (!here) {
                            if (at >= n) {
                                return;
                            }
                            at += utf8::decode(_text, at).second;
                        }
                        if (at > t) {
                            return;
                        }
                        pending.push(literal_match{_d.empty, at, at});
                    }
                };
                // the pending ones that begin before `start` emitted
                auto settle = [&](size_t start) SGCL_TXT_LAMBDA_INLINE {
                    while (!pending.empty() && pending[pending.head()].begin < start) {
                        literal_match m = pending.pop_front();
                        from = m.end;
                        empty_here = m.begin != m.end;
                        emit(m);
                    }
                };
                const bool has_empty = _d.has_empty;
                if (has_empty) {
                    empties(0);
                }
                uint32_t s = 0;
                size_t t = 0;   // the bytes read
                while (t < n) {
                    if (s == 0 && !has_empty && pending.empty()) {
                        t = skip(t);
                        if (t == n) {
                            break;
                        }
                    }
                    if constexpr (Sparse) {
                        s = _d.step(s, class_of[p[t]]);
                    } else {
                        s = next[size_t(s) * classes + class_of[p[t]]];
                    }
                    ++t;
                    if (s != 0) {
                        // A pattern's end that no pattern goes on from, with
                        // nothing pending and no empty pattern: final at once.
                        // Nothing still to come begins at or before it (a
                        // longer text from its start would be a child), what
                        // begins inside it loses to it, and the next search
                        // starts at its end: from the root, at the next byte
                        // that may start a pattern (the bookkeeping of the
                        // pending ones made {variables} 4 % slower than a
                        // search per match)
                        if (leaf[s] && pending.empty() && !has_empty) {
                            const size_t begin = t - depth[s];
                            if (begin >= from) {
                                emit(literal_match{output[s], begin, t});
                                from = t;
                                empty_here = true;
                                s = 0;
                                continue;
                            }
                        }
                        for (uint32_t o = output[s] != NoOutput ? s : link[s]; o != NoOutput; o = link[o]) {
                            size_t begin = t - depth[o];
                            if (begin >= from) {
                                offer(literal_match{output[o], begin, t});
                            }
                        }
                    }
                    if (has_empty) {
                        empties(t);
                    }
                    if (!pending.empty()) {
                        settle(t - depth[s]);
                    }
                }
                settle(n + 1);
            }

            template<bool Sparse>
            bool _find(size_t from, literal_match& out, bool empty_here) const noexcept {
                size_t n = _text.size();
                const uint8_t* p = reinterpret_cast<const uint8_t*>(_text.data());
                uint32_t classes = _d.classes;
                const uint32_t* next = _d.next.data();
                bool found = false;
                size_t best_begin = 0, best_end = 0;
                uint32_t best = 0;
                size_t limit = n;   // where the walk may stop once something is found
                uint32_t s = 0;
                size_t i = skip(from);
                if (_d.has_empty) {
                    // a pattern of no bytes is at `from` itself, the leftmost
                    // place there is, or at the next code point; a longer
                    // one starting earlier, or as early and preferred, wins
                    size_t at = from;
                    if (!empty_here) {
                        if (from >= n) {
                            return false;
                        }
                        at = from + utf8::decode(_text, from).second;
                    }
                    found = true;
                    best_begin = best_end = at;
                    best = _d.empty;
                    limit = at + _d.longest;
                    i = from;
                }
                for (; i < n && i < limit; ++i) {
                    if constexpr (Sparse) {
                        s = _d.step(s, _d.class_of[p[i]]);
                    } else {
                        s = next[size_t(s) * classes + _d.class_of[p[i]]];
                    }
                    if (s == 0) {
                        if (found) {
                            if (best_begin < i + 1) {
                                break;   // nothing in progress: no occurrence starts at or before the one found
                            }
                            continue;    // an empty one ahead: an occurrence may still start before it
                        }
                        size_t j = skip(i + 1);
                        i = j - 1;   // the loop's step brings it to j
                        continue;
                    }
                    for (uint32_t o = _d.output[s] != NoOutput ? s : _d.link[s]; o != NoOutput; o = _d.link[o]) {
                        size_t end = i + 1;
                        size_t begin = end - _d.depth[o];
                        if (begin < from) {
                            continue;
                        }
                        uint32_t k = _d.output[o];
                        if (!found || _better(begin, end, k, best_begin, best_end, best)) {
                            if (!found) {
                                limit = begin + _d.longest;
                            }
                            found = true;
                            best_begin = begin;
                            best_end = end;
                            best = k;
                        }
                    }
                    // The state is the longest end of the text read that
                    // begins a pattern: once it begins after the occurrence
                    // found, no pattern that starts at or before it is still
                    // being read, and nothing can beat it. The walk went on
                    // to the longest pattern's length past it, which a
                    // pattern of 77 KB beside short ones made 77 KB a match
                    // (close-txt, the multi_search fuzzing of 2026-10-14)
                    if (found && size_t(_d.depth[s]) + best_begin < i + 1) {
                        break;
                    }
                }
                if (found) {
                    out = literal_match{best, best_begin, best_end};
                }
                return found;
            }

            // Whether an occurrence beats the best so far: it starts earlier,
            // or at the same place and is listed first (longer, when the
            // longest is preferred, and then listed first)
            SGCL_INLINE_HOT bool _better(size_t begin, size_t end, uint32_t k, size_t best_begin, size_t best_end, uint32_t best) const noexcept {
                if (begin != best_begin) {
                    return begin < best_begin;
                }
                if (_d.prefer_longest && end != best_end) {
                    return end > best_end;
                }
                return k < best;
            }

            const MultiSearchData& _d;
            std::string_view _text;
        };
    }
}
