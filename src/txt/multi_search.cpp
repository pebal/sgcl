//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/txt/multi_search.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/aliases.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/txt/multi_search.h>
#include <src/txt/multi_search_state.h>
#include <sgcl/core/make_tracked.h>

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace sgcl::inline v1::txt {
    namespace detail {
        tracked_ptr<const MultiSearchData> build_multi_search(span<const string> given, bool longest) noexcept {
            // the patterns copied into the searcher's own vector, a word each
            // and no character, so that the caller's container may change
            // afterwards (DESIGN 1028)
            vector<string> patterns(given.begin(), given.end());
            auto d = make_tracked<MultiSearchData>();
            d->prefer_longest = longest;
            // the classes: a byte of no pattern is class 0, every other byte a
            // class of its own, numbered in the bytes' order (so that the
            // children sorted by byte are sorted by class): up to 257. Of
            // uint8_t, the 256th distinct byte wrapped to class 0
            bool present[256] = {};
            size_t total = 0;
            for (const auto& p : patterns) {
                for (char ch : p.as_string_view()) {
                    present[uint8_t(ch)] = true;
                }
                total += p.size();
            }
            for (int b = 0; b < 256; ++b) {
                if (present[b]) {
                    d->class_of[b] = uint16_t(d->classes++);
                }
            }
            const size_t classes = d->classes;
            // The trie, from the patterns in sorted order: a pattern shares
            // with the one before it the path of their common prefix and
            // adds the rest, each new state the last child of its parent;
            // no lookup of an edge. States in this order first (a state
            // each pattern byte at the most, reserved exactly), numbered
            // breadth first below.
            std::vector<uint32_t> order(patterns.size());
            for (uint32_t k = 0; k < order.size(); ++k) {
                order[k] = k;
            }
            std::stable_sort(order.begin(), order.end(),
                             [&](uint32_t a, uint32_t b) { return patterns[a].as_string_view() < patterns[b].as_string_view(); });
            std::vector<uint32_t> first_child, next_sibling, out, dep;
            std::vector<uint16_t> cls;
            auto make = [&](uint32_t depth, uint16_t c) {
                first_child.push_back(NoOutput);
                next_sibling.push_back(NoOutput);
                out.push_back(NoOutput);
                dep.push_back(depth);
                cls.push_back(c);
                return uint32_t(out.size() - 1);
            };
            first_child.reserve(total + 1);
            next_sibling.reserve(total + 1);
            out.reserve(total + 1);
            dep.reserve(total + 1);
            cls.reserve(total + 1);
            make(0, 0);
            std::vector<uint32_t> path{0};   // the states of the last pattern's path, by depth
            std::string_view last;
            bool all_single = !patterns.empty();
            for (uint32_t k : order) {
                std::string_view p = patterns[k].as_string_view();
                d->longest = p.size() > d->longest ? p.size() : d->longest;
                all_single &= p.size() == 1;
                if (p.empty()) {
                    if (!d->has_empty || k < d->empty) {
                        d->has_empty = true;
                        d->empty = k;
                    }
                    continue;
                }
                size_t common = 0;
                while (common < p.size() && common < last.size() && p[common] == last[common]) {
                    ++common;
                }
                // the child the last pattern took after the common prefix is
                // the last child there so far; the new one follows it
                uint32_t before = path.size() > common + 1 ? path[common + 1] : NoOutput;
                path.resize(common + 1);
                for (size_t i = common; i < p.size(); ++i) {
                    uint32_t t = make(uint32_t(i + 1), d->class_of[uint8_t(p[i])]);
                    if (i == common && before != NoOutput) {
                        next_sibling[before] = t;
                    } else {
                        first_child[path.back()] = t;
                    }
                    path.push_back(t);
                }
                if (out[path.back()] == NoOutput) {
                    out[path.back()] = k;   // the first listed of two equal patterns (a stable sort)
                }
                last = p;
            }
            std::vector<uint32_t>().swap(path);
            std::vector<uint32_t>().swap(order);
            d->single_bytes = all_single && !d->has_empty;
            // breadth first: the children of each state a run, in order
            const uint32_t states = uint32_t(out.size());
            d->states = states;
            std::vector<uint32_t> bfs(states);
            auto& begin = d->child_begin;
            begin.resize(size_t(states) + 1);
            uint32_t tail = 1;
            for (uint32_t h = 0; h < states; ++h) {
                begin[h] = tail;
                for (uint32_t c = first_child[bfs[h]]; c != NoOutput; c = next_sibling[c]) {
                    bfs[tail++] = c;
                }
            }
            begin[states] = tail;
            d->leaf.resize(states);
            for (uint32_t h = 0; h < states; ++h) {
                d->leaf[h] = uint8_t(h != 0 && begin[h] == begin[h + 1]);
            }
            std::vector<uint32_t>().swap(first_child);
            std::vector<uint32_t>().swap(next_sibling);
            // each array into the new order and the old one given back
            // before the next: the build holds one array of the two orders
            // at a time
            d->output.resize(states);
            for (uint32_t h = 0; h < states; ++h) {
                d->output[h] = out[bfs[h]];
            }
            std::vector<uint32_t>().swap(out);
            d->depth.resize(states);
            for (uint32_t h = 0; h < states; ++h) {
                d->depth[h] = dep[bfs[h]];
            }
            std::vector<uint32_t>().swap(dep);
            d->in_class.resize(states);
            for (uint32_t h = 0; h < states; ++h) {
                d->in_class[h] = cls[bfs[h]];
            }
            std::vector<uint16_t>().swap(cls);
            std::vector<uint32_t>().swap(bfs);
            // the dense rows: as many of the first states as DenseRowsFloor
            // and DenseRowsPerByte a pattern byte hold (the root always)
            const size_t row = classes * sizeof(uint32_t);
            const size_t budget = std::max(DenseRowsFloor, DenseRowsPerByte * total);
            const uint32_t dense = uint32_t(std::clamp<size_t>(budget / row, 1, states));
            d->dense = dense;
            auto& next = d->next;
            next.resize(size_t(dense) * classes);
            // the failures, breadth first (each state's is earlier), with
            // the rows of the dense states and the links to outputs
            auto& fail = d->fail;
            fail.assign(states, 0);
            d->link.assign(states, NoOutput);
            for (uint32_t s = 0; s < states; ++s) {
                const uint32_t f = fail[s];
                if (s) {
                    d->link[s] = d->output[f] != NoOutput ? f : d->link[f];
                }
                const uint32_t b = begin[s], e = begin[s + 1];
                for (uint32_t t = b; t < e; ++t) {
                    fail[t] = s ? d->step(f, d->in_class[t]) : 0;
                }
                if (s < dense) {
                    uint32_t* r = next.data() + size_t(s) * classes;
                    const uint32_t* fr = next.data() + size_t(f) * classes;   // f < s: its row is complete
                    for (size_t c = 0; c < classes; ++c) {
                        r[c] = s ? fr[c] : 0;
                    }
                    for (uint32_t t = b; t < e; ++t) {
                        r[d->in_class[t]] = t;
                    }
                }
            }
            if (dense == states) {
                // every row dense: the sparse edges are not asked
                vector<uint32_t>().swap(fail);
                vector<uint32_t>().swap(begin);
                vector<uint16_t>().swap(d->in_class);
            }
            // the bytes that leave the root
            int count = 0;
            for (int b = 0; b < 256; ++b) {
                if (d->class_of[b] && d->next[d->class_of[b]] != 0) {
                    if (count < 3) {
                        d->starts[count] = uint8_t(b);
                    }
                    d->start_class.add(uint8_t(b));
                    ++count;
                }
            }
            d->start_count = count > 3 ? 4 : count;
            d->start_class.finish();
            // past eight start bytes (32 words of prose: half the letters) a
            // start stands every few bytes and the automaton's step is the
            // cheaper way past them (count_words +2 % with the class skip)
            d->class_skips = d->start_class.exact && count <= 8;
            d->patterns = std::move(patterns);
            return tracked_ptr<const MultiSearchData>(std::move(d));
        }
    }

    auto replacer::_olds(const vector<pair<string, string>>& pairs) noexcept -> vector<string> {
        vector<string> out;
        out.reserve(pairs.size());
        for (const auto& p : pairs) {
            out.push_back(p.first);
        }
        return out;
    }

    auto replacer::_news(const vector<pair<string, string>>& pairs) noexcept -> vector<string> {
        vector<string> out;
        out.reserve(pairs.size());
        for (const auto& p : pairs) {
            out.push_back(p.second);
        }
        return out;
    }
}

namespace sgcl::inline v1::txt {
    size_t multi_searcher::size() const noexcept {
        return _data->patterns.size();
    }

    auto multi_searcher::pattern(size_t i) const noexcept -> const string& {
        return _data->patterns[i];
    }

    auto multi_searcher::find(string_view text, size_t from) const noexcept -> optional<literal_match> {
        literal_match m;
        if (!detail::MultiSearch(*_data, text).find(from, m)) {
            return nullopt;
        }
        return m;
    }
}

namespace sgcl::inline v1::txt {
    void multi_searcher::_each_erased(string_view text, void* f, void (*each)(void*, const literal_match&)) const {
        // one pass over the text (close-txt2): the searches one after
        // another, each from the end of the last match, without rereading
        detail::MultiSearch(*_data, text).each([&](const literal_match& m) { each(f, m); });
    }
}

namespace sgcl::inline v1::txt {
    auto multi_searcher::all(string_view text) const noexcept -> vector<literal_match> {
        vector<literal_match> out;
        // the walk with the lambda itself, not through _each's function pointer per match
        detail::MultiSearch(*_data, text).each([&](const literal_match& m) noexcept { out.push_back(m); });
        return out;
    }

    size_t multi_searcher::count(string_view text) const noexcept {
        size_t n = 0;
        detail::MultiSearch(*_data, text).each([&](const literal_match&) noexcept { ++n; });
        return n;
    }

    auto multi_searcher::replace(string_view text, span<const string> with) const -> string {
        std::string_view view = text;
        std::string out;
        out.reserve(view.size());
        size_t at = 0;
        detail::MultiSearch(*_data, view).each([&](const literal_match& m) {
            out.append(view.substr(at, m.begin - at));
            if (m.pattern < with.size()) {
                out.append(with[m.pattern].as_string_view());
            }
            at = m.end;
        });
        if (at < view.size()) {
            out.append(view.substr(at));
        }
        return string(out.data(), out.size());
    }
}
