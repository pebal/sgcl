//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/txt/detail/dictionary.h: the registry of the
// dictionaries the headers of sgcl/txt/dictionaries/ register, the reader of
// their automata and the cut of a run into words (DESIGN 538, [27])
#include <sgcl/txt/detail/dictionary.h>
#include <sgcl/txt/properties.h>
#include <sgcl/txt/segment.h>
#include <sgcl/core/utf8.h>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <string_view>

namespace sgcl::inline v1::txt::detail {
    namespace {
        // one registry a process, constant-initialised before any header's
        // registration runs
        constinit std::atomic<const Dictionary*> dictionary_registry[DictCount] = {};
        constinit std::atomic<bool> any_dictionary{false};
    }

    bool register_dictionary(const Dictionary* d) noexcept {
        if (d->slot < DictCount) {
            dictionary_registry[d->slot].store(d, std::memory_order_release);
            any_dictionary.store(true, std::memory_order_release);
        }
        return true;
    }

    uint8_t dictionary_slot(char32_t c) noexcept {
        if (c < 0x0E00) {
            return DictCount;
        }
        auto sa = [](char32_t x) {
            auto k = category_of_fn(x);
            return k == category::other_letter || k == category::modifier_letter
                || k == category::nonspacing_mark || k == category::spacing_mark;
        };
        if (c <= 0x0E7F) {
            return sa(c) ? DictThai : DictCount;
        }
        if (c <= 0x0EFF) {
            return sa(c) ? DictLao : DictCount;
        }
        if (c >= 0x1000 && c <= 0x109F) {
            return sa(c) ? DictBurmese : DictCount;
        }
        if (c >= 0x1780 && c <= 0x17FF) {
            return sa(c) ? DictKhmer : DictCount;
        }
        if (c >= 0x2E80) {
            if (c == 0x30FC) {
                return DictCjk;
            }
            auto s = script_of_fn(c);
            if (s == script::han || s == script::hiragana || s == script::katakana) {
                return DictCjk;
            }
        }
        return DictCount;
    }

    const Dictionary* registered_dictionary(char32_t c) noexcept {
        if (!any_dictionary.load(std::memory_order_relaxed)) {
            return nullptr;
        }
        uint8_t slot = dictionary_slot(c);
        return slot == DictCount ? nullptr : dictionary_registry[slot].load(std::memory_order_acquire);
    }

    namespace {
        // The words of a dictionary that begin a stretch of code points: for
        // each, how many code points it takes and its cost
        template<class Found>
        inline void dictionary_words(const Dictionary& d, const char32_t* points, size_t n, Found found) noexcept {
            if (!d.wide) {
                uint32_t edge = 0;
                for (size_t i = 0; i < n && i < d.longest; ++i) {
                    char32_t c = points[i];
                    uint32_t label = c == 0x200D ? 0xFF : c == 0x200C ? 0xFE : uint32_t(c - d.base);
                    if (label > 0xFF) {
                        return;
                    }
                    uint32_t hit;
                    if (i == 0) {
                        hit = d.root[label];
                        if (!hit) {
                            return;
                        }
                        --hit;
                    } else {
                        hit = UINT32_MAX;
                        for (uint32_t k = edge;; ++k) {
                            uint32_t e = d.edges[k];
                            if ((e >> 24) == label) {
                                hit = k;
                                break;
                            }
                            if ((e >> 22) & 1) {
                                break;                    // the last edge of the state
                            }
                        }
                        if (hit == UINT32_MAX) {
                            return;
                        }
                    }
                    uint32_t e = d.edges[hit];
                    if ((e >> 23) & 1) {
                        found(i + 1, 0u);
                    }
                    edge = e & 0x3FFFFF;
                    if (!edge) {
                        return;
                    }
                }
                return;
            }
            uint32_t edge = 0;
            for (size_t i = 0; i < n && i < d.longest; ++i) {
                char32_t c = points[i];
                uint32_t hit;
                if (i == 0) {
                    if (c >= d.root_limit) {
                        return;
                    }
                    hit = d.root[(uint32_t(d.root_index[c >> 6]) << 6) | (c & 63)];
                    if (!hit) {
                        return;
                    }
                    --hit;
                } else {
                    // the edges of a state are sorted by label, and the first
                    // says how many there are (511: that many or more)
                    uint32_t count = uint32_t(d.wide[edge] >> 31) & 0x1FF;
                    uint32_t end = edge + count;
                    if (count == 0x1FF) {
                        end = edge;
                        while (!((d.wide[end] >> 22) & 1)) {
                            ++end;
                        }
                        ++end;
                    }
                    uint32_t lo = edge, hi = end;
                    while (lo < hi) {
                        uint32_t mid = (lo + hi) / 2;
                        if (char32_t(d.wide[mid] & 0x1FFFFF) < c) {
                            lo = mid + 1;
                        } else {
                            hi = mid;
                        }
                    }
                    if (lo >= end || char32_t(d.wide[lo] & 0x1FFFFF) != c) {
                        return;
                    }
                    hit = lo;
                }
                uint64_t e = d.wide[hit];
                if ((e >> 21) & 1) {
                    found(i + 1, uint32_t(e >> 23) & 0xFF);
                }
                edge = uint32_t(e >> 40);
                if (!edge) {
                    return;
                }
            }
        }

    }

    // How far a word may reach and how much of a run one decision reads:
    // the dynamic programming below runs over a window of this many code
    // points from where a word begins (no allocation; the iterators of
    // segment.h stay what they are), and takes the first word of the best
    // way to cut the window
    inline constexpr size_t DictionaryWindow = 48;

    // The end of the word of a dictionary's script that begins at `pos`, in
    // bytes. South-East Asia: the cut of the window that leaves the fewest
    // code points outside every word, and of those the one of fewest words;
    // a stretch no word covers is one segment up to where a word can begin;
    // a cut falls only between two clusters (a mark stays with its letter),
    // and Thai's mai yamok (ๆ) and paiyannoi (ฯ) stay with the word before
    // them. Chinese and Japanese: the cheapest path of the dictionary's
    // costs, an ideograph or a kana no word holds a word of its own at a
    // high cost, a run of katakana no word holds (a loanword) one word.
    size_t dictionary_word_end(const Dictionary& d, std::string_view text, size_t pos) noexcept {
        char32_t points[DictionaryWindow];
        uint32_t at[DictionaryWindow + 1];       // the byte where each code point begins, and the end
        size_t n = 0;
        size_t i = pos;
        while (i < text.size() && n < DictionaryWindow) {
            auto [c, w] = utf8::decode(text, i);
            if (dictionary_slot(c) != d.slot && !(n && (c == 0x200D || c == 0x200C))) {
                break;
            }
            points[n] = c;
            at[n] = uint32_t(i - pos);
            ++n;
            i += w;
        }
        at[n] = uint32_t(i - pos);
        if (n == 0) {
            return pos + utf8::decode(text, pos).second;
        }
        // where a cut may fall: between two clusters. The run may end inside
        // one (a voiced mark after a kana is in no script's run, a window
        // may end in the middle of a cluster): it is then cut back to the
        // last cluster it holds whole, and a single cluster that reaches
        // past it is a word of its own
        bool cut[DictionaryWindow + 1] = {};
        cut[0] = true;
        for (size_t k = 0, b = pos; b < i;) {
            b = detail::cluster_end(text, b);
            while (k < n && pos + at[k] < b) {
                ++k;
            }
            if (k <= n && pos + at[k] == b) {
                cut[k] = true;
            }
        }
        // Thai and Lao write some vowels as letters of their own around the
        // consonant they sound after, outside its cluster: a leading vowel
        // (Thai เ แ โ ใ ไ, Lao ເ ແ ໂ ໃ ໄ) never ends a syllable and a
        // following one (Thai ะ า ำ ๅ, Lao ະ າ ຳ) never begins one, so no cut
        // falls after the first or before the second (the agreement with ICU
        // on CLDR's texts: Thai 91.6 to 91.9 %, Lao 95.8 to 95.5 %)
        if (d.slot == DictThai || d.slot == DictLao) {
            auto leading = [](char32_t c) { return (c >= 0x0E40 && c <= 0x0E44) || (c >= 0x0EC0 && c <= 0x0EC4); };
            auto following = [](char32_t c) {
                return c == 0x0E30 || c == 0x0E32 || c == 0x0E33 || c == 0x0E45 || c == 0x0EB0 || c == 0x0EB2 || c == 0x0EB3;
            };
            for (size_t k = 1; k < n; ++k) {
                if (cut[k] && (leading(points[k - 1]) || following(points[k]))) {
                    cut[k] = false;
                }
            }
        }
        while (n && !cut[n]) {
            --n;
        }
        if (n == 0) {
            return detail::cluster_end(text, pos);
        }
        constexpr uint32_t Far = UINT32_MAX;
        uint32_t cost[DictionaryWindow + 1];
        uint16_t words[DictionaryWindow + 1];
        uint8_t from[DictionaryWindow + 1];
        bool unknown[DictionaryWindow + 1] = {};
        for (size_t k = 0; k <= n; ++k) {
            cost[k] = Far;
            words[k] = 0xFFFF;
        }
        cost[0] = 0;
        words[0] = 0;
        bool cjk = d.wide != nullptr;
        auto better = [&](size_t to, uint32_t c, uint16_t w) {
            return c < cost[to] || (c == cost[to] && w < words[to]);
        };
        for (size_t k = 0; k < n; ++k) {
            if (cost[k] == Far || !cut[k]) {
                continue;
            }
            dictionary_words(d, points + k, n - k, [&](size_t len, uint32_t word_cost) {
                size_t to = k + len;
                if (!cut[to]) {
                    return;
                }
                uint32_t c = cost[k] + (cjk ? word_cost : 0);
                uint16_t w = uint16_t(words[k] + 1);
                if (better(to, c, w)) {
                    cost[to] = c;
                    words[to] = w;
                    from[to] = uint8_t(k);
                    unknown[to] = false;
                }
            });
            // a cluster no word begins with: a segment of its own (merged
            // below with the unknown ones beside it)
            size_t next = k + 1;
            while (next < n && !cut[next]) {
                ++next;
            }
            if (cjk) {
                // a run of katakana no word holds is a loanword: one word
                auto katakana = [](char32_t c) {
                    return c == 0x30FC || script_of_fn(c) == script::katakana;
                };
                if (katakana(points[k]) && (k == 0 || !katakana(points[k - 1]))) {
                    size_t end = k;
                    while (end < n && katakana(points[end])) {
                        ++end;
                    }
                    if (end - k > 1) {
                        uint32_t c = cost[k] + d.unknown_cost;
                        if (better(end, c, uint16_t(words[k] + 1))) {
                            cost[end] = c;
                            words[end] = uint16_t(words[k] + 1);
                            from[end] = uint8_t(k);
                            unknown[end] = false;
                        }
                    }
                }
                uint32_t c = cost[k] + d.unknown_cost;
                if (better(next, c, uint16_t(words[k] + 1))) {
                    cost[next] = c;
                    words[next] = uint16_t(words[k] + 1);
                    from[next] = uint8_t(k);
                    unknown[next] = true;
                }
            } else {
                uint32_t c = cost[k] + uint32_t(next - k);
                if (better(next, c, uint16_t(words[k] + 1))) {
                    cost[next] = c;
                    words[next] = uint16_t(words[k] + 1);
                    from[next] = uint8_t(k);
                    unknown[next] = true;
                }
            }
        }
        // the path, back from the end, to its first segment
        uint8_t path[DictionaryWindow + 1];
        size_t steps = 0;
        for (size_t k = n; k; k = from[k]) {
            path[steps++] = uint8_t(k);
        }
        // path[steps - 1] ends the first segment; the unknown ones that
        // follow it go with it, and so does a Thai repetition mark
        size_t s = steps - 1;
        size_t end = path[s];
        bool first_unknown = unknown[end];
        while (s > 0 && !cjk) {
            size_t next = path[s - 1];
            bool join = (first_unknown && unknown[next])
                     || (end < n && (points[end] == 0x0E46 || points[end] == 0x0E2F));
            if (!join) {
                break;
            }
            end = next;
            --s;
        }
        return pos + at[end];
    }
}

namespace sgcl::inline v1::txt {
    bool has_dictionary(script s) noexcept {
        uint8_t slot = s == script::thai ? detail::DictThai
                     : s == script::lao ? detail::DictLao
                     : s == script::khmer ? detail::DictKhmer
                     : s == script::myanmar ? detail::DictBurmese
                     : s == script::han || s == script::hiragana || s == script::katakana ? detail::DictCjk
                     : detail::DictCount;
        return slot != detail::DictCount
            && detail::dictionary_registry[slot].load(std::memory_order_acquire) != nullptr;
    }
}
