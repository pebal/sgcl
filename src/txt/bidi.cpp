//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/txt/bidi.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/family.h>
#include <sgcl/core/string.h>
#include <sgcl/core/utf8.h>
#include <sgcl/core/vector.h>
#include <sgcl/txt/bidi.h>
#include <sgcl/txt/detail/lent.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string_view>

namespace sgcl::inline v1::txt {
    namespace detail {
        Paragraph::Paragraph(std::string_view text, direction ask) noexcept
        : _points(_scratch->points)
        , _at(_scratch->at)
        , _initial(_scratch->initial)
        , _types(_scratch->types)
        , _levels(_scratch->levels)
        , _explicit(_scratch->explicit_levels)
        , _paragraphs(_scratch->paragraphs)
        , _partner(_scratch->partner) {
            _points.reserve(text.size());
            _at.reserve(text.size());
            for (size_t i = 0; i < text.size();) {
                auto [c, n] = utf8::decode(text, i);
                _points.push_back(c);
                _at.push_back(i);
                i += n;
            }
            _initial.reserve(_points.size());
            size_t first = 0;
            bool isolates = false;
            for (size_t i = 0, n = _points.size(); i < n; ++i) {
                bidi t = bidi_of(_points[i]);
                _initial.push_back(t);
                isolates |= is_isolate_initiator(t) | (t == bidi::pdi);
                if (t == bidi::b && !_cr_lf(i)) [[unlikely]] {
                    _paragraphs.push_back({first, i + 1, 0, 0});
                    first = i + 1;
                }
            }
            if (first < _points.size()) {
                _paragraphs.push_back({first, _points.size(), 0, 0});
            }
            if (isolates) [[unlikely]] {
                _match_isolates();
            }
            _types = _initial;
            _levels.assign(_points.size(), 0);
            for (auto& para : _paragraphs) {
                _from = para.first;
                _to = para.last;
                para.level = ask == direction::left_to_right ? 0
                           : ask == direction::right_to_left ? 1
                           : _first_strong(_from, _to);
                _level = para.level;
                _explicit_levels();
            }
            // X10 and the runs are built from the levels X1 to X8
            // set, not from the ones I1 and I2 go on to change: a
            // sequence resolved early would otherwise decide what the
            // next one sees on its side
            _explicit = _levels;
            for (auto& para : _paragraphs) {
                _from = para.first;
                _to = para.last;
                _level = para.level;
                _sequences();
                _reset_whitespace();
            }
            // what the text as a whole is said to run as: its first
            // paragraph, or what was asked of an empty one
            _level = !_paragraphs.empty() ? _paragraphs.front().level
                   : ask == direction::right_to_left ? 1 : 0;
        }

        auto Paragraph::order() const noexcept -> const ScratchVector<size_t>& {
            auto& out = _scratch->order;
            out.clear();
            for (auto& para : _paragraphs) {
                size_t start = out.size();
                for (size_t i = para.first; i < para.last; ++i) {
                    if (!removed(i)) {
                        out.push_back(i);
                    }
                }
                para.order_end = out.size();
                uint8_t highest = 0;
                uint8_t lowest_odd = MaxDepth + 2;
                for (size_t k = start; k < out.size(); ++k) {
                    highest = std::max(highest, _levels[out[k]]);
                    if (_levels[out[k]] % 2) {
                        lowest_odd = std::min(lowest_odd, _levels[out[k]]);
                    }
                }
                for (uint8_t l = highest; l >= lowest_odd && l > 0; --l) {
                    for (size_t i = start; i < out.size();) {
                        if (_levels[out[i]] < l) {
                            ++i;
                            continue;
                        }
                        size_t j = i;
                        while (j < out.size() && _levels[out[j]] >= l) {
                            ++j;
                        }
                        std::reverse(out.begin() + ptrdiff_t(i), out.begin() + ptrdiff_t(j));
                        i = j;
                    }
                }
            }
            return out;
        }

        uint8_t Paragraph::_first_strong(size_t from, size_t to) const noexcept {
            for (size_t i = from; i < to; ++i) {
                auto t = _initial[i];
                if (is_isolate_initiator(t)) {
                    i = _matching_pdi(i, to);
                    continue;
                }
                if (t == bidi::l) {
                    return 0;
                }
                if (t == bidi::r || t == bidi::al) {
                    return 1;
                }
            }
            return 0;
        }

        SGCL_NOINLINE void Paragraph::_match_isolates() noexcept {
            _partner.resize(_points.size());
            auto& open = _scratch->isolates;
            for (auto& para : _paragraphs) {
                open.clear();
                for (size_t i = para.first; i < para.last; ++i) {
                    auto t = _initial[i];
                    if (is_isolate_initiator(t)) {
                        _partner[i] = para.last;
                        open.push_back(i);
                    } else if (t == bidi::pdi) {
                        if (open.empty()) {
                            _partner[i] = para.last;
                        } else {
                            _partner[open.back()] = i;
                            _partner[i] = open.back();
                            open.pop_back();
                        }
                    }
                }
            }
        }

        void Paragraph::_explicit_levels() noexcept {
            auto& stack = _scratch->stack;
            stack.clear();
            stack.push_back({_level, bidi::on, false});
            unsigned overflow_isolate = 0, overflow_embedding = 0, valid_isolate = 0;
            for (size_t i = _from, to = _to; i < to; ++i) {
                auto t = _initial[i];
                switch (t) {
                    case bidi::rle:
                    case bidi::lre:
                    case bidi::rlo:
                    case bidi::lro: {
                        _levels[i] = stack.back().level;
                        bool rtl = t == bidi::rle || t == bidi::rlo;
                        uint8_t next = rtl ? uint8_t((stack.back().level + 1) | 1)
                                           : uint8_t((stack.back().level + 2) & ~1);
                        if (next <= MaxDepth && !overflow_isolate && !overflow_embedding) {
                            stack.push_back({next, t == bidi::rlo ? bidi::r
                                                 : t == bidi::lro ? bidi::l : bidi::on, false});
                        } else if (!overflow_isolate) {
                            ++overflow_embedding;
                        }
                        break;
                    }
                    case bidi::rli:
                    case bidi::lri:
                    case bidi::fsi: {
                        bool rtl = t == bidi::rli;
                        if (t == bidi::fsi) {
                            rtl = _first_strong(i + 1, _matching_pdi(i, _to)) == 1;
                        }
                        _levels[i] = stack.back().level;
                        if (stack.back().override_status != bidi::on) {
                            _types[i] = stack.back().override_status;
                        }
                        uint8_t next = rtl ? uint8_t((stack.back().level + 1) | 1)
                                           : uint8_t((stack.back().level + 2) & ~1);
                        if (next <= MaxDepth && !overflow_isolate && !overflow_embedding) {
                            ++valid_isolate;
                            stack.push_back({next, bidi::on, true});
                        } else {
                            ++overflow_isolate;
                        }
                        break;
                    }
                    case bidi::pdi: {
                        if (overflow_isolate) {
                            --overflow_isolate;
                        } else if (valid_isolate) {
                            overflow_embedding = 0;
                            while (!stack.back().isolate) {
                                stack.pop_back();
                            }
                            stack.pop_back();
                            --valid_isolate;
                        }
                        _levels[i] = stack.back().level;
                        if (stack.back().override_status != bidi::on) {
                            _types[i] = stack.back().override_status;
                        }
                        break;
                    }
                    case bidi::pdf: {
                        _levels[i] = stack.back().level;
                        if (overflow_isolate) {
                            // nothing: an isolate is open above it
                        } else if (overflow_embedding) {
                            --overflow_embedding;
                        } else if (!stack.back().isolate && stack.size() >= 2) {
                            stack.pop_back();
                        }
                        break;
                    }
                    case bidi::b: {
                        stack.resize(1);
                        overflow_isolate = overflow_embedding = valid_isolate = 0;
                        _levels[i] = _level;
                        break;
                    }
                    default: {
                        _levels[i] = stack.back().level;
                        if (stack.back().override_status != bidi::on) {
                            _types[i] = stack.back().override_status;
                        }
                        break;
                    }
                }
            }
        }

        void Paragraph::_sequences() noexcept {
            auto& significant = _scratch->significant;
            significant.clear();
            for (size_t i = _from, to = _to; i < to; ++i) {
                if (!is_removed_by_x9(_initial[i])) {
                    significant.push_back(i);
                }
            }
            if (significant.empty()) {
                return;
            }
            // the level runs, over the characters X9 left: each one
            // a stretch [first, last) of the significant ones
            auto& runs = _scratch->runs;
            runs.clear();
            for (size_t k = 0; k < significant.size();) {
                size_t j = k;
                uint8_t l = _explicit[significant[k]];
                while (j < significant.size() && _explicit[significant[j]] == l) {
                    ++j;
                }
                runs.push_back({k, j});
                k = j;
            }
            auto& used = _scratch->used;
            used.assign(runs.size(), 0);
            auto& sequence = _scratch->sequence;
            for (size_t r = 0; r < runs.size(); ++r) {
                if (used[r]) {
                    continue;
                }
                // a sequence starts at a run whose first character is
                // not a PDI that closes an isolate initiator
                size_t first = significant[runs[r].first];
                if (_initial[first] == bidi::pdi && _opens_of(first) != _to) {
                    continue;
                }
                sequence.clear();
                size_t at = r;
                for (;;) {
                    used[at] = 1;
                    sequence.append(significant.begin() + runs[at].first, significant.begin() + runs[at].last);
                    size_t last = significant[runs[at].last - 1];
                    if (!is_isolate_initiator(_initial[last])) {
                        break;
                    }
                    size_t pdi = _matching_pdi(last, _to);
                    if (pdi == _to) {
                        break;
                    }
                    size_t next = _run_of(runs, pdi);
                    if (next == runs.size() || used[next]) {
                        break;
                    }
                    at = next;
                }
                _resolve(sequence);
            }
        }

        size_t Paragraph::_run_of(const ScratchVector<BidiRun>& runs, size_t at) const noexcept {
            auto& significant = _scratch->significant;
            size_t lo = 0, hi = runs.size();
            while (lo < hi) {
                size_t mid = lo + (hi - lo) / 2;
                if (significant[runs[mid].first] < at) {
                    lo = mid + 1;
                } else {
                    hi = mid;
                }
            }
            return lo < runs.size() && significant[runs[lo].first] == at ? lo : runs.size();
        }

        void Paragraph::_resolve(const ScratchVector<size_t>& s) noexcept {
            if (s.empty()) {
                return;
            }
            uint8_t level = _explicit[s.front()];
            // X10: the direction on either side of the sequence
            bidi sos = _side(s.front(), level, true);
            bidi eos = _side(s.back(), level, false);

            auto type = [&](size_t k) -> bidi& { return _types[s[k]]; };
            size_t n = s.size();

            // W1: a mark takes the type of what it follows
            for (size_t k = 0; k < n; ++k) {
                if (type(k) == bidi::nsm) {
                    bidi before = k ? type(k - 1) : sos;
                    type(k) = is_isolate_initiator(before) || before == bidi::pdi ? bidi::on : before;
                }
            }
            // W2: a European number after an Arabic letter is Arabic.
            // One pass carrying the last strong type, as the standard
            // states it: a walk back from every number to the strong
            // type before it was n²/2 over a paragraph of digits (the
            // audit of 2026-10-09, txt-unicode 4). W2 changes no
            // strong type, so what the walk found is what the pass
            // carries.
            {
                bidi strong = sos;
                for (size_t k = 0; k < n; ++k) {
                    auto t = type(k);
                    if (t == bidi::l || t == bidi::r || t == bidi::al) {
                        strong = t;
                    } else if (t == bidi::en && strong == bidi::al) {
                        type(k) = bidi::an;
                    }
                }
            }
            // W3: an Arabic letter is a right to left one from here on
            for (size_t k = 0; k < n; ++k) {
                if (type(k) == bidi::al) {
                    type(k) = bidi::r;
                }
            }
            // W4: one separator between two numbers of a kind
            for (size_t k = 1; k + 1 < n; ++k) {
                if (type(k) == bidi::es && type(k - 1) == bidi::en && type(k + 1) == bidi::en) {
                    type(k) = bidi::en;
                } else if (type(k) == bidi::cs && type(k - 1) == type(k + 1)
                           && (type(k - 1) == bidi::en || type(k - 1) == bidi::an)) {
                    type(k) = type(k - 1);
                }
            }
            // W5: a run of terminators beside a European number
            for (size_t k = 0; k < n; ++k) {
                if (type(k) != bidi::et) {
                    continue;
                }
                size_t j = k;
                while (j < n && type(j) == bidi::et) {
                    ++j;
                }
                bool before = k > 0 && type(k - 1) == bidi::en;
                bool after = j < n && type(j) == bidi::en;
                if (before || after) {
                    for (size_t m = k; m < j; ++m) {
                        type(m) = bidi::en;
                    }
                }
                k = j - 1;
            }
            // W6: what is left of the separators and terminators is neutral
            for (size_t k = 0; k < n; ++k) {
                if (type(k) == bidi::es || type(k) == bidi::et || type(k) == bidi::cs) {
                    type(k) = bidi::on;
                }
            }
            // W7: a European number after a left to right letter is
            // one. One pass carrying the last strong type, as W2: the
            // walk back from every number was n²/2 where the nearest
            // strong type is R ("\u05D0" and a run of digits), which
            // leaves the numbers as they are (found by the review of
            // the audit's fix, txt-unicode 4). A number made L stood
            // after an L itself, so carrying the letters alone is the
            // same answer.
            {
                bidi strong = sos;
                for (size_t k = 0; k < n; ++k) {
                    auto t = type(k);
                    if (t == bidi::l || t == bidi::r) {
                        strong = t;
                    } else if (t == bidi::en && strong == bidi::l) {
                        type(k) = bidi::l;
                    }
                }
            }
            _brackets(s, sos, level);
            // N1, N2: a run of neutrals between two of a kind takes
            // that kind, and otherwise the direction of the paragraph
            for (size_t k = 0; k < n; ++k) {
                if (!_neutral(type(k))) {
                    continue;
                }
                size_t j = k;
                while (j < n && _neutral(type(j))) {
                    ++j;
                }
                bidi before = k ? _strong_of(type(k - 1)) : sos;
                bidi after = j < n ? _strong_of(type(j)) : eos;
                bidi value = before == after && (before == bidi::l || before == bidi::r)
                           ? before : (level % 2 ? bidi::r : bidi::l);
                for (size_t m = k; m < j; ++m) {
                    type(m) = value;
                }
                k = j - 1;
            }
            // I1, I2: the levels the types ask for
            for (size_t k = 0; k < n; ++k) {
                auto t = type(k);
                uint8_t& l = _levels[s[k]];
                if (level % 2 == 0) {
                    if (t == bidi::r) {
                        l = uint8_t(level + 1);
                    } else if (t == bidi::an || t == bidi::en) {
                        l = uint8_t(level + 2);
                    }
                } else if (t == bidi::l || t == bidi::an || t == bidi::en) {
                    l = uint8_t(level + 1);
                }
            }
        }

        void Paragraph::_brackets(const ScratchVector<size_t>& s, bidi sos, uint8_t level) noexcept {
            auto& stack = _scratch->brackets;
            auto& pairs = _scratch->pairs;
            stack.clear();
            pairs.clear();
            for (size_t k = 0; k < s.size(); ++k) {
                if (_types[s[k]] != bidi::on) {
                    continue;
                }
                auto b = bracket_of(_points[s[k]]);
                if (!b) {
                    continue;
                }
                if (b->opens) {
                    if (stack.size() == 63) {
                        return;                       // BD16: the stack is that deep and no deeper
                    }
                    stack.push_back({bracket_canonical(b->other), k});
                } else {
                    char32_t here = bracket_canonical(_points[s[k]]);
                    for (size_t d = stack.size(); d > 0;) {
                        --d;
                        if (stack[d].closing == here) {
                            pairs.push_back({stack[d].at, k});
                            stack.resize(d);
                            break;
                        }
                    }
                }
            }
            std::sort(pairs.begin(), pairs.end(), [](const BidiRun& a, const BidiRun& b) {
                return a.first != b.first ? a.first < b.first : a.last < b.last;
            });
            bidi embedding = level % 2 ? bidi::r : bidi::l;
            for (auto [from, to] : pairs) {
                bool strong_embedding = false, strong_other = false;
                for (size_t k = from + 1; k < to; ++k) {
                    bidi t = _strong_of(_types[s[k]]);
                    if (t != bidi::l && t != bidi::r) {
                        continue;
                    }
                    (t == embedding ? strong_embedding : strong_other) = true;
                }
                bidi value = bidi::on;
                if (strong_embedding) {
                    value = embedding;                 // N0 b
                } else if (strong_other) {
                    // N0 c: what stands before the pair decides
                    bidi before = sos;
                    for (size_t k = from; k > 0;) {
                        --k;
                        bidi t = _strong_of(_types[s[k]]);
                        if (t == bidi::l || t == bidi::r) {
                            before = t;
                            break;
                        }
                    }
                    value = before == (embedding == bidi::l ? bidi::r : bidi::l)
                          ? (embedding == bidi::l ? bidi::r : bidi::l) : embedding;
                }
                if (value == bidi::on) {
                    continue;                          // N0 d: left to the rules that follow
                }
                _types[s[from]] = value;
                _types[s[to]] = value;
                // the marks that follow a bracket go with it
                for (size_t k = from + 1; k < s.size() && _initial[s[k]] == bidi::nsm; ++k) {
                    _types[s[k]] = value;
                }
                for (size_t k = to + 1; k < s.size() && _initial[s[k]] == bidi::nsm; ++k) {
                    _types[s[k]] = value;
                }
            }
        }

        auto Paragraph::_side(size_t at, uint8_t level, bool before) const noexcept -> bidi {
            uint8_t other = _level;
            if (before) {
                for (size_t i = at; i > _from;) {
                    --i;
                    if (!is_removed_by_x9(_initial[i])) {
                        other = _explicit[i];
                        break;
                    }
                }
            } else if (!is_isolate_initiator(_initial[at]) || _matching_pdi(at, _to) != _to) {
                other = _level;
                for (size_t i = at + 1; i < _to; ++i) {
                    if (!is_removed_by_x9(_initial[i])) {
                        other = _explicit[i];
                        break;
                    }
                }
            }
            uint8_t higher = std::max(level, other);
            return higher % 2 ? bidi::r : bidi::l;
        }

        void Paragraph::_reset_whitespace() noexcept {
            auto resettable = [&](size_t i) {
                auto t = _initial[i];
                return t == bidi::ws || is_isolate_initiator(t) || t == bidi::pdi
                    || is_removed_by_x9(t);
            };
            size_t from = _from, to = _to;
            uint8_t level = _level;
            for (size_t i = from; i < to; ++i) {
                auto t = _initial[i];
                if (t == bidi::s || t == bidi::b) {
                    _levels[i] = level;
                    for (size_t j = i; j > from;) {
                        --j;
                        if (!resettable(j)) {
                            break;
                        }
                        _levels[j] = level;
                    }
                }
            }
            for (size_t i = to; i > from;) {
                --i;
                if (!resettable(i)) {
                    break;
                }
                _levels[i] = level;
            }
        }
    }

    vector<size_t> visual_order(string_view text, direction paragraph) noexcept {
        detail::Paragraph p(text, paragraph);
        auto& at = p.positions();
        auto& order = p.order();
        vector<size_t> out;
        out.reserve(order.size());
        for (auto i : order) {
            out.push_back(at[i]);
        }
        return out;
    }

    bidi_runs::bidi_runs(const string_slice& given, direction paragraph) noexcept
    : _text(given) {
        const string_slice& text = _text;
        detail::Paragraph p(text.as_string_view(), paragraph);
        _level = p.level();
        auto& order = p.order();
        auto& levels = p.levels();
        auto& at = p.positions();
        auto end_of = [&](size_t i) {
            return i + 1 < p.size() ? at[i + 1] : text.size();
        };
        // a piece is as long as the characters stay next to each
        // other in the text and at one level; the pieces are found
        // first and the vector made once at their count, where
        // growing it one piece at a time left a managed buffer behind
        // at every doubling
        // A piece ends where its paragraph does, each being a line
        // of its own: it is looked for inside the paragraph's stretch
        // of the order
        auto piece_end = [&](size_t k, size_t end) {
            size_t j = k;
            uint8_t l = levels[order[k]];
            while (j + 1 < end && levels[order[j + 1]] == l
                   && (l % 2 ? order[j + 1] + 1 == order[j] : order[j] + 1 == order[j + 1])) {
                ++j;
            }
            return j;
        };
        auto& paragraphs = p.paragraphs();
        size_t pieces = 0;
        for (size_t k = 0; const auto& para : paragraphs) {
            for (; k < para.order_end; k = piece_end(k, para.order_end) + 1) {
                ++pieces;
            }
        }
        _runs.reserve(pieces);
        for (size_t k = 0; const auto& para : paragraphs) {
            while (k < para.order_end) {
                size_t j = piece_end(k, para.order_end);
                uint8_t l = levels[order[k]];
                size_t from = l % 2 ? order[j] : order[k];
                size_t to = l % 2 ? order[k] : order[j];
                _runs.push_back({text.subslice(at[from], end_of(to) - at[from]), l});
                k = j + 1;
            }
        }
    }
}

namespace sgcl::inline v1::txt {
    namespace detail {
        string mirror_text(const string& text, const uint8_t* levels, size_t count) noexcept {
            auto v = text.as_string_view();
            // The width of the answer is the sum of the widths, and a
            // mirror need not be as wide as what it stands for: nothing
            // may be counted in characters here. This pass only asks,
            // and over a text with nothing to mirror — which is most of
            // them — it is the whole of the work.
            ptrdiff_t grew = 0;
            size_t changed = 0;
            for (size_t i = 0, k = 0; i < v.size(); ++k) {
                auto [c, n] = utf8::decode(v, i);
                char32_t m = k < count && (levels[k] & 1) ? mirrored_of_fn(c) : c;
                if (m != c) {
                    ++changed;
                    grew += ptrdiff_t(utf8::width(m)) - ptrdiff_t(n);
                }
                i += n;
            }
            if (!changed) {
                return text;
            }
            // written in place into the string's object
            return sgcl::detail::StringAccess::bounded<string>(size_t(ptrdiff_t(v.size()) + grew), [&](char* chars) {
                char* w = chars;
                size_t done = 0;                 // how much of the text is already copied
                for (size_t i = 0, k = 0; i < v.size(); ++k) {
                    auto [c, n] = utf8::decode(v, i);
                    char32_t m = k < count && (levels[k] & 1) ? mirrored_of_fn(c) : c;
                    if (m != c) {
                        // the run of bytes before it, as they stand, and
                        // then the mirror in place of the character itself
                        sgcl::detail::copy_bytes(w, v.data() + done, i - done);
                        w += i - done;
                        w += utf8::encode(m, w);
                        done = i + n;
                    }
                    i += n;
                }
                sgcl::detail::copy_bytes(w, v.data() + done, v.size() - done);
                w += v.size() - done;
                return size_t(w - chars);
            });
        }
    }
}
