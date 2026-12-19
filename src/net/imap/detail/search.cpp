//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of src/net/imap/detail/search.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/aliases.h>
#include <sgcl/core/string.h>
#include <sgcl/txt/case.h>
#include <src/net/imap/detail/search.h>
#include <src/net/imap/detail/syntax.h>

#include <cstdint>
#include <cstdlib>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace sgcl::inline v1::net::imap::detail {
    Needle::Needle(std::string_view s) {
        ascii = is_ascii(s);
        if (ascii) {
            folded = to_lower(s);
        } else {
            string f = txt::fold_case(string(s));
            folded = std::string(f.as_string_view());
            ascii = is_ascii(folded);   // a needle that folds to ASCII (the Kelvin sign, sharp s) matches an ASCII text too
        }
        _factor();
    }

    namespace {
        // The longest-reaching greatest suffix of x under a byte order
        // (Reverse: the order turned around): its start and its period. One
        // pass: `best` the start of the greatest suffix so far, `rival` a
        // later start read against it `k` bytes along, `period` the period
        // of what `best` has shown so far. A rival byte smaller than best's
        // loses with every start up to it (the period grows to reach past
        // it); a greater one becomes the best; an equal run of a whole
        // period moves the rival on by that period. O(m), no memory.
        template<bool Reverse>
        pair<size_t, size_t> greatest_suffix(std::string_view x) noexcept {
            const size_t m = x.size();
            size_t best = 0;
            size_t rival = 1;
            size_t k = 0;
            size_t period = 1;
            while (rival + k < m) {
                unsigned char a = static_cast<unsigned char>(x[best + k]);
                unsigned char b = static_cast<unsigned char>(x[rival + k]);
                if (a == b) {
                    if (k + 1 == period) {
                        rival += period;
                        k = 0;
                    } else {
                        ++k;
                    }
                } else if (Reverse ? b > a : b < a) {
                    rival += k + 1;
                    k = 0;
                    period = rival - best;
                } else {
                    best = rival;
                    rival = best + 1;
                    k = 0;
                    period = 1;
                }
            }
            return {best, period};
        }
    }

    // Crochemore and Perrin's critical factorization: of the greatest
    // suffixes under a byte order and under its reverse, the one starting
    // later cuts the needle where the local period is the needle's period.
    // When the part left of the cut recurs one period on, the needle is
    // periodic with that period (a window moved by it keeps what matched);
    // otherwise no occurrence lies closer than past the longer part, and
    // the step after a matched right part is that.
    void Needle::_factor() noexcept {
        const size_t m = folded.size();
        if (m == 0) {
            return;
        }
        auto up = greatest_suffix<false>(folded);
        auto down = greatest_suffix<true>(folded);
        auto [c, p] = up.first >= down.first ? up : down;
        cut = c;
        if (c + p <= m && std::string_view(folded).substr(0, c) == std::string_view(folded).substr(p, c)) {
            periodic = true;
            shift = p;
        } else {
            periodic = false;
            shift = (c > m - c ? c : m - c) + 1;
        }
        if (m >= LastTableFrom) {
            // the distance from each byte's last place in the needle to its
            // end (the needle's length for a byte it does not hold); 0 for
            // the last byte, the window then read as without the table
            skips.reset(new uint32_t[256]);
            const uint32_t far = m > UINT32_MAX ? UINT32_MAX : uint32_t(m);
            for (size_t b = 0; b < 256; ++b) {
                skips[b] = far;
            }
            for (size_t i = m - 1 > UINT32_MAX ? m - 1 - UINT32_MAX : 0; i < m; ++i) {
                skips[static_cast<unsigned char>(folded[i])] = uint32_t(m - 1 - i);
            }
        }
    }

    ThreadNode::~ThreadNode() {
        std::vector<std::unique_ptr<ThreadNode>> rest = std::move(children);
        while (!rest.empty()) {
            std::unique_ptr<ThreadNode> n = std::move(rest.back());
            rest.pop_back();
            if (!n) {
                continue;   // a child moved out (the merge of two dummies)
            }
            for (auto& c : n->children) {
                rest.push_back(std::move(c));
            }
            n->children.clear();   // n ends with no children: no recursion
        }
    }
}
