//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The library's order of char and the walk of the code points (DESIGN 755,
// 719, 725, 716) on any bytes, against a model over unsigned char. The
// input is cut in two halves; what must hold:
//   - == and <=> of the halves as vector<char>, as slice<char> of those
//     vectors, as string and as string_slice (the text's operators)
//     equal the model's std::lexicographical_compare_three_way over
//     unsigned char;
//   - sort(), stable_sort(), min(), max(), is_sorted(), binary_search(),
//     lower_bound() and upper_bound() of a vector<char> of the first half
//     equal std::sort of a copy with an unsigned comparator;
//   - a sorted_set<char> and a flat_set<char> of the first half iterate in
//     the model's sorted order without duplicates; a priority_queue<char>
//     pops the model's order reversed;
//   - the code points of the whole input, walked forward by
//     begin<char32_t>() of a string and of a text slice, equal the walk
//     backward from end<char32_t>() reversed (positions and widths) and
//     the positions utf8::decode gives; their count is utf8::count.
// Built with libFuzzer (tests/fuzz/run.sh tests/core/fuzz/order_fuzz.cpp)
// or replayed by the library's own driver (tests/fuzz/driver.cpp).
#include <sgcl/core.h>

#include <algorithm>
#include <compare>
#include <cstdint>
#include <cstring>
#include <string_view>
#include <utility>
#include <vector>

namespace {
    using namespace sgcl;

    void check(bool ok) {
        if (!ok) {
            __builtin_trap();
        }
    }

    bool unsigned_less(char a, char b) noexcept {
        return static_cast<unsigned char>(a) < static_cast<unsigned char>(b);
    }

    std::strong_ordering model_order(std::string_view a, std::string_view b) {
        return std::lexicographical_compare_three_way(a.begin(), a.end(), b.begin(), b.end(), [](char x, char y) { return static_cast<unsigned char>(x) <=> static_cast<unsigned char>(y); });
    }

    void comparisons(std::string_view a, std::string_view b) {
        auto expected = model_order(a, b);
        vector<char> va(a.begin(), a.end()), vb(b.begin(), b.end());
        check((va <=> vb) == expected);
        check((va == vb) == (a == b));
        check((va.as_slice() <=> vb.as_slice()) == expected);   // a slice<char>: a text slice, the text's operators
        check((va.as_slice() == vb.as_slice()) == (a == b));
        string sa(a), sb(b);
        check((sa <=> sb) == expected);
        check((sa == sb) == (a == b));
        check((sa.as_slice() <=> sb.as_slice()) == expected);
        check((sa.as_slice() == sb.as_slice()) == (a == b));
        check((sa <=> sb.as_slice()) == expected && (sa.as_slice() <=> sb) == expected);
    }

    void sorting(std::string_view a, char probe) {
        std::vector<char> model(a.begin(), a.end());
        std::sort(model.begin(), model.end(), unsigned_less);
        vector<char> v(a.begin(), a.end());
        check(v.is_sorted() == std::is_sorted(a.begin(), a.end(), unsigned_less));
        v.sort();
        check(std::equal(v.begin(), v.end(), model.begin(), model.end()));
        check(v.is_sorted());
        vector<char> w(a.begin(), a.end());
        w.stable_sort();
        check(std::equal(w.begin(), w.end(), model.begin(), model.end()));
        if (!model.empty()) {
            check(v.min() == model.front() && v.max() == model.back());
            vector<char> u(a.begin(), a.end());
            check(u.min() == model.front() && u.max() == model.back());
        }
        check(v.binary_search(probe) == std::binary_search(model.begin(), model.end(), probe, unsigned_less));
        check(v.lower_bound(probe) - v.begin() == std::lower_bound(model.begin(), model.end(), probe, unsigned_less) - model.begin());
        check(v.upper_bound(probe) - v.begin() == std::upper_bound(model.begin(), model.end(), probe, unsigned_less) - model.begin());
        std::vector<char> unique = model;
        unique.erase(std::unique(unique.begin(), unique.end()), unique.end());
        sorted_set<char> ss(a.begin(), a.end());
        check(std::equal(ss.begin(), ss.end(), unique.begin(), unique.end()));
        flat_set<char> fs(a.begin(), a.end());
        check(std::equal(fs.begin(), fs.end(), unique.begin(), unique.end()));
        priority_queue<char> pq(a.begin(), a.end());
        for (auto it = model.rbegin(); it != model.rend(); ++it) {
            check(pq.top() == *it);
            pq.pop();
        }
        check(pq.empty());
    }

    template<class Text>
    std::vector<std::pair<size_t, size_t>> forward_walk(const Text& t) {
        std::vector<std::pair<size_t, size_t>> out;
        for (auto it = t.template begin<char32_t>(); it != t.template end<char32_t>(); ++it) {
            out.emplace_back(it.pos(), it.width());
        }
        return out;
    }

    template<class Text>
    std::vector<std::pair<size_t, size_t>> backward_walk(const Text& t) {
        std::vector<std::pair<size_t, size_t>> out;
        for (auto it = t.template end<char32_t>(); it != t.template begin<char32_t>();) {
            --it;
            out.emplace_back(it.pos(), it.width());
        }
        std::reverse(out.begin(), out.end());
        return out;
    }

    void code_points(std::string_view s) {
        std::vector<std::pair<size_t, size_t>> expected;
        std::vector<char32_t> points;
        for (size_t i = 0; i < s.size();) {
            auto [c, n] = utf8::decode(s, i);
            // the backward decoder over libFuzzer's exact-size buffer (the walks below run over managed
            // copies): the code point before i + n is the one at i, with its width
            auto [last, m] = utf8::decode_last(s, i + n);
            check(last == c && m == n);
            expected.emplace_back(i, n);
            points.push_back(c);
            i += n;
        }
        check(utf8::decode_last(s, 0).second == 0);
        string text(s);
        check(forward_walk(text) == expected);
        check(backward_walk(text) == expected);
        check(forward_walk(text.as_slice()) == expected);
        check(backward_walk(text.as_slice()) == expected);
        check(size_t(std::ranges::distance(text.begin<char32_t>(), text.end<char32_t>())) == utf8::count(s));
        check(text.begin<char32_t>() == text.runes().begin() && text.end<char32_t>() == text.runes().end());
        size_t k = 0;
        for (auto it = text.begin<char32_t>(); it != text.end<char32_t>(); ++it, ++k) {
            check(*it == points[k]);
        }
        check(k == points.size());
        if (!points.empty()) {
            auto last = text.end<char32_t>();
            --last;
            check(*last == points.back());
        }
    }
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    std::string_view all(reinterpret_cast<const char*>(data), size);
    std::string_view a = all.substr(0, size / 2), b = all.substr(size / 2);
    comparisons(a, b);
    comparisons(b, a);
    comparisons(a, a);
    sorting(a, size ? char(data[size - 1]) : '\0');
    code_points(all);
    return 0;
}
