//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of src/codec/detail/exr_dwa.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/codec/detail/float_pixels.h>
#include <sgcl/codec/detail/simd.h>
#include <sgcl/compress/detail/inflate.h>
#include <sgcl/compress/level.h>
#include <sgcl/compress/zlib.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/vector.h>
#include <src/codec/detail/exr_codecs.h>
#include <src/codec/detail/exr_dwa.h>
#include <src/codec/detail/jpeg_huffman.h>

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace sgcl::inline v1::codec::detail::openexr {
    const std::vector<DwaRule>& dwa_default_rules() {
        static const std::vector<DwaRule>* const r = new std::vector<DwaRule>{
            {"R", 0, DwaScheme::dct, false, 1},   {"R", 0, DwaScheme::dct, false, 2},  {"G", 1, DwaScheme::dct, false, 1},
            {"G", 1, DwaScheme::dct, false, 2},   {"B", 2, DwaScheme::dct, false, 1},  {"B", 2, DwaScheme::dct, false, 2},
            {"Y", -1, DwaScheme::dct, false, 1},  {"Y", -1, DwaScheme::dct, false, 2}, {"BY", -1, DwaScheme::dct, false, 1},
            {"BY", -1, DwaScheme::dct, false, 2}, {"RY", -1, DwaScheme::dct, false, 1}, {"RY", -1, DwaScheme::dct, false, 2},
            {"A", -1, DwaScheme::rle, false, 0},  {"A", -1, DwaScheme::rle, false, 1}, {"A", -1, DwaScheme::rle, false, 2}};
        return *r;
    }

    DwaTables* make_dwa_tables() noexcept {
        auto* t = new DwaTables;
        for (uint32_t i = 0; i < 65536; ++i) {
            const float f = half_to_float(uint16_t(i));
            if (!std::isfinite(f)) {
                t->to_linear[i] = 0;
                t->to_nonlinear[i] = 0;
                continue;
            }
            const double s = f < 0 ? -1.0 : 1.0, x = std::fabs(double(f));
            t->to_linear[i] = float_to_half(float(s * (x <= 1.0 ? std::pow(x, 2.2) : std::exp(2.2 * (x - 1.0)))));
            t->to_nonlinear[i] = float_to_half(float(s * (x <= 1.0 ? std::pow(x, 1.0 / 2.2) : std::log(x) / 2.2 + 1.0)));
        }
        const double pi = 3.14159265358979323846;
        for (int k = 0; k < 8; ++k) {
            for (int n = 0; n < 8; ++n) {
                t->basis[k][n] = float((k == 0 ? std::sqrt(0.125) : 0.5) * std::cos((2 * n + 1) * k * pi / 16.0));
                t->basis_t[n][k] = t->basis[k][n];
            }
        }
        return t;
    }

    void dwa_idct_portable(float (&b)[64], const float (&c)[8][8]) noexcept {
        float t[64];
        bool below = false;   // a coefficient past the first row
        for (int v = 0; v < 8; ++v) {
            float acc[8] = {};
            const float* row = b + 8 * v;
            bool any = false;
            for (int u = 0; u < 8; ++u) {
                any = any || row[u] != 0.0f;
            }
            if (any) {
                below = below || v > 0;
                for (int u = 0; u < 8; ++u) {
                    const float f = row[u];
                    for (int x = 0; x < 8; ++x) {
                        acc[x] += f * c[u][x];
                    }
                }
            }
            for (int x = 0; x < 8; ++x) {
                t[8 * v + x] = acc[x];
            }
        }
        if (!below) {
            for (int y = 0; y < 8; ++y) {
                for (int x = 0; x < 8; ++x) {
                    b[8 * y + x] = t[x] * c[0][0];
                }
            }
            return;
        }
        for (int y = 0; y < 8; ++y) {
            float acc[8] = {};
            for (int v = 0; v < 8; ++v) {
                const float k = c[v][y];
                for (int x = 0; x < 8; ++x) {
                    acc[x] += k * t[8 * v + x];
                }
            }
            for (int x = 0; x < 8; ++x) {
                b[8 * y + x] = acc[x];
            }
        }
    }

#if (SGCL_CODEC_NEON)
    void dwa_idct(float (&b)[64], const float (&c)[8][8]) noexcept {
        float32x4_t cl[8], ch[8];
        for (int u = 0; u < 8; ++u) {
            cl[u] = vld1q_f32(c[u]);
            ch[u] = vld1q_f32(c[u] + 4);
        }
        float32x4_t tl[8], th[8];
        uint32x4_t nz = vdupq_n_u32(0);
        for (int v = 0; v < 8; ++v) {
            const float32x4_t lo = vld1q_f32(b + 8 * v), hi = vld1q_f32(b + 8 * v + 4);
            if (v > 0) {
                nz = vorrq_u32(nz, vorrq_u32(vtstq_u32(vreinterpretq_u32_f32(lo), vdupq_n_u32(0x7fffffff)),
                                             vtstq_u32(vreinterpretq_u32_f32(hi), vdupq_n_u32(0x7fffffff))));
            }
            float32x4_t al = vmulq_laneq_f32(cl[0], lo, 0), ah = vmulq_laneq_f32(ch[0], lo, 0);
            al = vfmaq_laneq_f32(al, cl[1], lo, 1);
            ah = vfmaq_laneq_f32(ah, ch[1], lo, 1);
            al = vfmaq_laneq_f32(al, cl[2], lo, 2);
            ah = vfmaq_laneq_f32(ah, ch[2], lo, 2);
            al = vfmaq_laneq_f32(al, cl[3], lo, 3);
            ah = vfmaq_laneq_f32(ah, ch[3], lo, 3);
            al = vfmaq_laneq_f32(al, cl[4], hi, 0);
            ah = vfmaq_laneq_f32(ah, ch[4], hi, 0);
            al = vfmaq_laneq_f32(al, cl[5], hi, 1);
            ah = vfmaq_laneq_f32(ah, ch[5], hi, 1);
            al = vfmaq_laneq_f32(al, cl[6], hi, 2);
            ah = vfmaq_laneq_f32(ah, ch[6], hi, 2);
            al = vfmaq_laneq_f32(al, cl[7], hi, 3);
            ah = vfmaq_laneq_f32(ah, ch[7], hi, 3);
            tl[v] = al;
            th[v] = ah;
        }
        if (vmaxvq_u32(nz) == 0) {
            const float32x4_t lo = vmulq_n_f32(tl[0], c[0][0]), hi = vmulq_n_f32(th[0], c[0][0]);
            for (int y = 0; y < 8; ++y) {
                vst1q_f32(b + 8 * y, lo);
                vst1q_f32(b + 8 * y + 4, hi);
            }
            return;
        }
        // the columns: line y is Σv c[v][y] t[v], c's column y in two vectors
        for (int y = 0; y < 8; ++y) {
            float32x4_t al = vmulq_n_f32(tl[0], c[0][y]), ah = vmulq_n_f32(th[0], c[0][y]);
            for (int v = 1; v < 8; ++v) {
                al = vfmaq_n_f32(al, tl[v], c[v][y]);
                ah = vfmaq_n_f32(ah, th[v], c[v][y]);
            }
            vst1q_f32(b + 8 * y, al);
            vst1q_f32(b + 8 * y + 4, ah);
        }
    }
#elif defined(SGCL_CODEC_SSE2)
    void dwa_idct(float (&b)[64], const float (&c)[8][8]) noexcept {
        __m128 cl[8], ch[8];
        for (int u = 0; u < 8; ++u) {
            cl[u] = _mm_loadu_ps(c[u]);
            ch[u] = _mm_loadu_ps(c[u] + 4);
        }
        // the rows: Σu b[v][u] c[u], products and sums in the plain road's order
        __m128 tl[8], th[8];
        const __m128i magnitude = _mm_set1_epi32(0x7fffffff), zero = _mm_setzero_si128();
        __m128i nz = zero;
        for (int v = 0; v < 8; ++v) {
            const __m128 lo = _mm_loadu_ps(b + 8 * v), hi = _mm_loadu_ps(b + 8 * v + 4);
            if (v > 0) {
                nz = _mm_or_si128(nz, _mm_and_si128(_mm_or_si128(_mm_castps_si128(lo), _mm_castps_si128(hi)), magnitude));
            }
            __m128 al = _mm_mul_ps(cl[0], _mm_shuffle_ps(lo, lo, 0x00)), ah = _mm_mul_ps(ch[0], _mm_shuffle_ps(lo, lo, 0x00));
            al = _mm_add_ps(al, _mm_mul_ps(cl[1], _mm_shuffle_ps(lo, lo, 0x55)));
            ah = _mm_add_ps(ah, _mm_mul_ps(ch[1], _mm_shuffle_ps(lo, lo, 0x55)));
            al = _mm_add_ps(al, _mm_mul_ps(cl[2], _mm_shuffle_ps(lo, lo, 0xAA)));
            ah = _mm_add_ps(ah, _mm_mul_ps(ch[2], _mm_shuffle_ps(lo, lo, 0xAA)));
            al = _mm_add_ps(al, _mm_mul_ps(cl[3], _mm_shuffle_ps(lo, lo, 0xFF)));
            ah = _mm_add_ps(ah, _mm_mul_ps(ch[3], _mm_shuffle_ps(lo, lo, 0xFF)));
            al = _mm_add_ps(al, _mm_mul_ps(cl[4], _mm_shuffle_ps(hi, hi, 0x00)));
            ah = _mm_add_ps(ah, _mm_mul_ps(ch[4], _mm_shuffle_ps(hi, hi, 0x00)));
            al = _mm_add_ps(al, _mm_mul_ps(cl[5], _mm_shuffle_ps(hi, hi, 0x55)));
            ah = _mm_add_ps(ah, _mm_mul_ps(ch[5], _mm_shuffle_ps(hi, hi, 0x55)));
            al = _mm_add_ps(al, _mm_mul_ps(cl[6], _mm_shuffle_ps(hi, hi, 0xAA)));
            ah = _mm_add_ps(ah, _mm_mul_ps(ch[6], _mm_shuffle_ps(hi, hi, 0xAA)));
            al = _mm_add_ps(al, _mm_mul_ps(cl[7], _mm_shuffle_ps(hi, hi, 0xFF)));
            ah = _mm_add_ps(ah, _mm_mul_ps(ch[7], _mm_shuffle_ps(hi, hi, 0xFF)));
            tl[v] = al;
            th[v] = ah;
        }
        if (_mm_movemask_epi8(_mm_cmpeq_epi32(nz, zero)) == 0xffff) {
            const __m128 k = _mm_set1_ps(c[0][0]);
            const __m128 lo = _mm_mul_ps(tl[0], k), hi = _mm_mul_ps(th[0], k);
            for (int y = 0; y < 8; ++y) {
                _mm_storeu_ps(b + 8 * y, lo);
                _mm_storeu_ps(b + 8 * y + 4, hi);
            }
            return;
        }
        // the columns: line y is Σv c[v][y] t[v]
        for (int y = 0; y < 8; ++y) {
            __m128 k = _mm_set1_ps(c[0][y]);
            __m128 al = _mm_mul_ps(tl[0], k), ah = _mm_mul_ps(th[0], k);
            for (int v = 1; v < 8; ++v) {
                k = _mm_set1_ps(c[v][y]);
                al = _mm_add_ps(al, _mm_mul_ps(tl[v], k));
                ah = _mm_add_ps(ah, _mm_mul_ps(th[v], k));
            }
            _mm_storeu_ps(b + 8 * y, al);
            _mm_storeu_ps(b + 8 * y + 4, ah);
        }
    }
#endif

    void dwa_fdct_portable(float (&b)[64], const float (&c)[8][8]) noexcept {
        float t[64];
        for (int y = 0; y < 8; ++y) {
            float acc[8] = {};
            for (int x = 0; x < 8; ++x) {
                const float f = b[8 * y + x];
                for (int u = 0; u < 8; ++u) {
                    acc[u] += f * c[u][x];
                }
            }
            for (int u = 0; u < 8; ++u) {
                t[8 * y + u] = acc[u];
            }
        }
        for (int v = 0; v < 8; ++v) {
            float acc[8] = {};
            for (int y = 0; y < 8; ++y) {
                const float k = c[v][y];
                for (int u = 0; u < 8; ++u) {
                    acc[u] += k * t[8 * y + u];
                }
            }
            for (int u = 0; u < 8; ++u) {
                b[8 * v + u] = acc[u];
            }
        }
    }

#if defined(SGCL_CODEC_NEON)
    void dwa_fdct(float (&b)[64], const float (&c)[8][8], const float (&ct)[8][8]) noexcept {
        float32x4_t kl[8], kh[8];
        for (int x = 0; x < 8; ++x) {
            kl[x] = vld1q_f32(ct[x]);
            kh[x] = vld1q_f32(ct[x] + 4);
        }
        // the rows: t[y][u] = Σx b[y][x] c[u][x], u in the lanes
        float32x4_t tl[8], th[8];
        for (int y = 0; y < 8; ++y) {
            const float32x4_t lo = vld1q_f32(b + 8 * y), hi = vld1q_f32(b + 8 * y + 4);
            float32x4_t al = vmulq_laneq_f32(kl[0], lo, 0), ah = vmulq_laneq_f32(kh[0], lo, 0);
            al = vfmaq_laneq_f32(al, kl[1], lo, 1);
            ah = vfmaq_laneq_f32(ah, kh[1], lo, 1);
            al = vfmaq_laneq_f32(al, kl[2], lo, 2);
            ah = vfmaq_laneq_f32(ah, kh[2], lo, 2);
            al = vfmaq_laneq_f32(al, kl[3], lo, 3);
            ah = vfmaq_laneq_f32(ah, kh[3], lo, 3);
            al = vfmaq_laneq_f32(al, kl[4], hi, 0);
            ah = vfmaq_laneq_f32(ah, kh[4], hi, 0);
            al = vfmaq_laneq_f32(al, kl[5], hi, 1);
            ah = vfmaq_laneq_f32(ah, kh[5], hi, 1);
            al = vfmaq_laneq_f32(al, kl[6], hi, 2);
            ah = vfmaq_laneq_f32(ah, kh[6], hi, 2);
            al = vfmaq_laneq_f32(al, kl[7], hi, 3);
            ah = vfmaq_laneq_f32(ah, kh[7], hi, 3);
            tl[y] = al;
            th[y] = ah;
        }
        // the columns: b[v][u] = Σy c[v][y] t[y][u]
        for (int v = 0; v < 8; ++v) {
            float32x4_t al = vmulq_n_f32(tl[0], c[v][0]), ah = vmulq_n_f32(th[0], c[v][0]);
            for (int y = 1; y < 8; ++y) {
                al = vfmaq_n_f32(al, tl[y], c[v][y]);
                ah = vfmaq_n_f32(ah, th[y], c[v][y]);
            }
            vst1q_f32(b + 8 * v, al);
            vst1q_f32(b + 8 * v + 4, ah);
        }
    }
#elif defined(SGCL_CODEC_SSE2)
    void dwa_fdct(float (&b)[64], const float (&c)[8][8], const float (&ct)[8][8]) noexcept {
        __m128 kl[8], kh[8];
        for (int x = 0; x < 8; ++x) {
            kl[x] = _mm_loadu_ps(ct[x]);
            kh[x] = _mm_loadu_ps(ct[x] + 4);
        }
        __m128 tl[8], th[8];
        for (int y = 0; y < 8; ++y) {
            __m128 f = _mm_set1_ps(b[8 * y]);
            __m128 al = _mm_mul_ps(kl[0], f), ah = _mm_mul_ps(kh[0], f);
            for (int x = 1; x < 8; ++x) {
                f = _mm_set1_ps(b[8 * y + x]);
                al = _mm_add_ps(al, _mm_mul_ps(kl[x], f));
                ah = _mm_add_ps(ah, _mm_mul_ps(kh[x], f));
            }
            tl[y] = al;
            th[y] = ah;
        }
        for (int v = 0; v < 8; ++v) {
            __m128 k = _mm_set1_ps(c[v][0]);
            __m128 al = _mm_mul_ps(tl[0], k), ah = _mm_mul_ps(th[0], k);
            for (int y = 1; y < 8; ++y) {
                k = _mm_set1_ps(c[v][y]);
                al = _mm_add_ps(al, _mm_mul_ps(tl[y], k));
                ah = _mm_add_ps(ah, _mm_mul_ps(th[y], k));
            }
            _mm_storeu_ps(b + 8 * v, al);
            _mm_storeu_ps(b + 8 * v + 4, ah);
        }
    }
#endif

    bool dwa_schemes(const std::vector<DwaRule>& rules, const std::vector<std::string_view>& names, const std::vector<BlockChannel>& bc,
                            std::vector<DwaScheme>& scheme, std::vector<int>& csc, std::vector<size_t>& group, size_t& groups,
                            std::vector<uint8_t>* used) {
        const size_t n = bc.size();
        scheme.assign(n, DwaScheme::unknown);
        csc.assign(n, -1);
        group.assign(n, SIZE_MAX);
        groups = 0;
        if (used) {
            used->assign(rules.size(), 0);
        }
        struct Key {
            int type;
            std::string_view text;   // a rule's suffix (or its lowered copy), a channel's
            size_t place;            // the rule's place in the list: the first of equal keys is the first rule
        };
        auto lower = [](std::string_view text, std::string& into) {
            into.assign(text);
            for (char& ch : into) {
                ch = ch >= 'A' && ch <= 'Z' ? char(ch + 32) : ch;
            }
        };
        auto before = [](const Key& a, const Key& b) {
            if (a.type != b.type) {
                return a.type < b.type;
            }
            const int k = a.text.compare(b.text);
            return k != 0 ? k < 0 : a.place < b.place;
        };
        std::vector<Key> exact, any_case;
        std::vector<std::string> lowered(rules.size());   // the case-blind rules' suffixes, lowered (the keys view them)
        for (size_t r = 0; r < rules.size(); ++r) {
            if (rules[r].nocase) {
                lower(rules[r].suffix, lowered[r]);
                any_case.push_back(Key{rules[r].type, lowered[r], r});
            } else {
                exact.push_back(Key{rules[r].type, rules[r].suffix, r});
            }
        }
        std::sort(exact.begin(), exact.end(), before);
        std::sort(any_case.begin(), any_case.end(), before);
        // the place of the first rule of a type and a text in keys, SIZE_MAX for none
        auto first = [&](const std::vector<Key>& keys, const Key& key) {
            auto it = std::lower_bound(keys.begin(), keys.end(), key, before);
            return it != keys.end() && it->type == key.type && it->text == key.text ? it->place : SIZE_MAX;
        };
        // the names' prefixes and suffixes are views of them (memory survey
        // E13: a copy of each made 300 B a channel)
        std::vector<std::string_view> prefix(n);
        std::string folded;   // a suffix lowered, for the case-blind rules
        for (size_t c = 0; c < n; ++c) {
            const std::string_view name = names[c];
            const size_t dot = name.rfind('.');
            const std::string_view suffix = dot == std::string_view::npos ? name : name.substr(dot + 1);
            prefix[c] = dot == std::string_view::npos ? std::string_view() : name.substr(0, dot + 1);
            const size_t in_case = first(exact, Key{bc[c].type, suffix, 0});
            size_t r = in_case;
            if (!any_case.empty()) {
                lower(suffix, folded);
                r = std::min(in_case, first(any_case, Key{bc[c].type, folded, 0}));
            }
            if (r != SIZE_MAX) {
                scheme[c] = rules[r].scheme;
                csc[c] = rules[r].scheme == DwaScheme::dct ? rules[r].csc : -1;
                if (used) {
                    (*used)[r] = 1;
                }
            }
            if (scheme[c] == DwaScheme::dct && bc[c].type == 0) {
                return false;
            }
        }
        // the color groups: the channels with a place sorted by prefix (a
        // stable sort: a run of one prefix starts at its first channel),
        // the runs numbered in the order of their first channel
        std::vector<size_t> placed;
        for (size_t c = 0; c < n; ++c) {
            if (csc[c] >= 0) {
                placed.push_back(c);
            }
        }
        std::stable_sort(placed.begin(), placed.end(), [&](size_t a, size_t b) { return prefix[a] < prefix[b]; });
        std::vector<size_t> starts;
        for (size_t i = 0; i < placed.size(); ++i) {
            if (i == 0 || prefix[placed[i]] != prefix[placed[i - 1]]) {
                starts.push_back(i);
            }
        }
        std::vector<size_t> runs(starts.size());
        for (size_t k = 0; k < runs.size(); ++k) {
            runs[k] = k;
        }
        std::sort(runs.begin(), runs.end(), [&](size_t a, size_t b) { return placed[starts[a]] < placed[starts[b]]; });
        for (size_t g = 0; g < runs.size(); ++g) {
            const size_t r = runs[g];
            const size_t last = r + 1 < starts.size() ? starts[r + 1] : placed.size();
            for (size_t i = starts[r]; i < last; ++i) {
                group[placed[i]] = g;
            }
        }
        groups = runs.size();
        return true;
    }

    void dwa_sets(const std::vector<BlockChannel>& bc, const std::vector<DwaScheme>& scheme, const std::vector<int>& csc,
                         const std::vector<size_t>& group, size_t groups, std::vector<long>& slots, std::vector<DwaSet>& sets) {
        const size_t n = bc.size();
        sets.clear();
        slots.assign(3 * groups, -1);
        for (size_t c = 0; c < n; ++c) {
            if (group[c] != SIZE_MAX && slots[3 * group[c] + size_t(csc[c])] < 0) {
                slots[3 * group[c] + size_t(csc[c])] = long(c);
            }
        }
        std::vector<uint8_t> in_set(n, 0);
        for (size_t g = 0; g < groups; ++g) {
            const long* slot = slots.data() + 3 * g;
            if (slot[0] < 0 || slot[1] < 0 || slot[2] < 0) {
                continue;
            }
            const auto& r = bc[size_t(slot[0])];
            bool same = true;
            for (int k = 1; k < 3; ++k) {
                same = same && bc[size_t(slot[k])].nx == r.nx && bc[size_t(slot[k])].ny == r.ny;
            }
            if (!same) {
                continue;
            }
            DwaSet s{3, {size_t(slot[0]), size_t(slot[1]), size_t(slot[2])}};
            for (int k = 0; k < 3; ++k) {
                in_set[s.ch[k]] = 1;
            }
            sets.push_back(s);
        }
        for (size_t c = 0; c < n; ++c) {
            if (scheme[c] == DwaScheme::dct && !in_set[c]) {
                sets.push_back(DwaSet{1, {c, 0, 0}});
            }
        }
    }

    bool dwa_classify(const std::vector<DwaRule>& rules, const std::vector<std::string_view>& names, const std::vector<BlockChannel>& bc,
                             std::vector<DwaScheme>& scheme, std::vector<DwaSet>& sets, std::vector<uint8_t>* used) {
        std::vector<int> csc;
        std::vector<size_t> group;
        std::vector<long> slots;
        size_t groups = 0;
        if (!dwa_schemes(rules, names, bc, scheme, csc, group, groups, used)) {
            return false;
        }
        dwa_sets(bc, scheme, csc, group, groups, slots, sets);
        return true;
    }

    void dwa_offsets(const std::vector<BlockChannel>& bc, std::vector<size_t>& offset) {
        offset.resize(bc.size());
        size_t w = 0;
        for (size_t c = 0; c < bc.size(); ++c) {
            offset[c] = w;
            w += bc[c].nx * bc[c].ny * (type_size(bc[c].type) / 2);
        }
    }

    bool dwa_rules(const uint8_t* p, size_t n, std::vector<DwaRule>& rules) {
        rules.clear();
        size_t i = 0;
        while (i < n) {
            const size_t start = i;
            while (i < n && p[i] != 0) {
                ++i;
            }
            if (n - i < 3 || rules.size() >= 1024) {
                return false;
            }
            DwaRule r;
            r.suffix.assign(reinterpret_cast<const char*>(p + start), i - start);
            const uint8_t v = p[i + 1], t = p[i + 2];
            i += 3;
            r.csc = int(v >> 4) - 1;
            const int s = (v >> 2) & 3;
            if (r.csc > 2 || s > 2 || t > 2) {
                return false;
            }
            r.scheme = DwaScheme(s);
            r.nocase = v & 1;
            r.type = t;
            rules.push_back(std::move(r));
        }
        return true;
    }

    bool dwa_dct_decode(const DwaSet& s, const std::vector<BlockChannel>& bc, const std::vector<size_t>& offset, uint16_t* words,
                               const uint16_t* ac, size_t ac_count, size_t& ac_at, const uint16_t* dc, const DwaTables& t) noexcept {
        const size_t nx = bc[s.ch[0]].nx, ny = bc[s.ch[0]].ny;
        const size_t bx = (nx + 7) / 8, by = (ny + 7) / 8, nb = bx * by;
        float blk[3][64];
        for (size_t yb = 0; yb < by; ++yb) {
            for (size_t xb = 0; xb < bx; ++xb) {
                const size_t bi = yb * bx + xb;
                for (int k = 0; k < s.comps; ++k) {
                    float(&b)[64] = blk[k];
                    if (ac_at > ac_count) {
                        return false;
                    }
                    const float d = half_to_float(dc[size_t(k) * nb + bi]);
                    const uint16_t* a = ac + ac_at;
                    if (*a == 0xff00) {
                        // DC alone: a flat block, the DC over 8
                        ++ac_at;
                        const float v = d * 0.125f;
                        for (int i = 0; i < 64; ++i) {
                            b[i] = v;
                        }
                        continue;
                    }
                    for (int i = 0; i < 64; ++i) {
                        b[i] = 0.0f;
                    }
                    b[0] = d;
                    // without a branch on the word's kind (runs and values
                    // mix unpredictably): a run writes the 0 its place holds
                    // and moves on by its length, the end of the block by 64
                    const uint16_t* const a0 = a;
                    for (int z = 1; z < 64;) {
                        const uint16_t w = *a++;
                        const bool run = (w >> 8) == 0xff;
                        b[ZigZag[z]] = run ? 0.0f : half_to_float(w);
                        z += run ? (w == 0xff00 ? 64 : int(w & 0xff)) : 1;
                    }
                    ac_at += size_t(a - a0);
                    dwa_idct(b, t.basis);
                }
                const size_t x0 = xb * 8, y0 = yb * 8;
                const size_t w8 = std::min<size_t>(8, nx - x0), h8 = std::min<size_t>(8, ny - y0);
                if (s.comps == 3) {
                    for (int i = 0; i < 64; ++i) {
                        dwa_csc_inverse(blk[0][i], blk[1][i], blk[2][i]);
                    }
                }
                for (int k = 0; k < s.comps; ++k) {
                    const size_t c = s.ch[k];
                    uint16_t* plane = words + offset[c];
                    const bool f32 = bc[c].type == 2;
                    for (size_t y = 0; y < h8; ++y) {
                        const float* src = blk[k] + 8 * y;
                        if (f32) {
                            uint16_t* dst = plane + 2 * ((y0 + y) * nx + x0);
                            for (size_t x = 0; x < w8; ++x) {
                                const uint32_t bits = std::bit_cast<uint32_t>(half_to_float(t.to_linear[float_to_half(src[x])]));
                                dst[2 * x] = uint16_t(bits);
                                dst[2 * x + 1] = uint16_t(bits >> 16);
                            }
                        } else {
                            // the eight to halves at once (the processor's
                            // conversion of a vector), then the table
                            uint16_t h[8];
                            for (int x = 0; x < 8; ++x) {
                                h[x] = float_to_half(src[x]);
                            }
                            uint16_t* dst = plane + (y0 + y) * nx + x0;
                            for (size_t x = 0; x < w8; ++x) {
                                dst[x] = t.to_linear[h[x]];
                            }
                        }
                    }
                }
            }
        }
        return ac_at <= ac_count;
    }

    DwaStatus dwa_decode(const uint8_t* in, size_t n, const std::vector<std::string_view>& names, const std::vector<BlockChannel>& bc, uint16_t* words,
                                DwaState& st, compress::detail::InflateState& inflate, uint64_t most) {
        if (n < DwaHeadSize) {
            return DwaStatus::corrupt;
        }
        uint64_t f[DwaFields];
        for (int k = 0; k < DwaFields; ++k) {
            f[k] = dwa_le64(in + 8 * k);
        }
        if (f[DwaVersion] == 1) {
            return DwaStatus::unsupported;   // before OpenEXR 2.2: rules not in the block
        }
        if (f[DwaVersion] != 2 || f[DwaAcCompression] > 1) {
            return DwaStatus::corrupt;
        }
        size_t at = DwaHeadSize;
        if (n - at < 2) {
            return DwaStatus::corrupt;
        }
        const size_t rule_size = le16(in + at);
        if (rule_size < 2 || rule_size > n - at) {
            return DwaStatus::corrupt;
        }
        // the rules parsed, and the channels classed by them, again only
        // where they differ from the last block's (the names and the types
        // are the file's); the sets made for each block (its sizes may
        // split a set)
        const uint8_t* rp = in + at + 2;
        const size_t rn = rule_size - 2;
        if (!st.have_rules || st.rule_bytes.size() != rn || (rn && std::memcmp(st.rule_bytes.data(), rp, rn) != 0)) {
            st.have_rules = false;
            if (!dwa_rules(rp, rn, st.rules) || !dwa_schemes(st.rules, names, bc, st.scheme, st.csc, st.group, st.groups)) {
                return DwaStatus::corrupt;
            }
            st.rule_bytes.assign(rp, rp + rn);
            st.have_rules = true;
        }
        dwa_sets(bc, st.scheme, st.csc, st.group, st.groups, st.slots, st.sets);
        at += rule_size;
        // the streams' sizes, against what the channels hold
        uint64_t unknown_raw = 0, rle_raw = 0, dc_count = 0, ac_bound = 0;
        for (size_t c = 0; c < bc.size(); ++c) {
            const uint64_t bytes = uint64_t(bc[c].nx) * bc[c].ny * type_size(bc[c].type);
            if (st.scheme[c] == DwaScheme::unknown) {
                unknown_raw += bytes;
            } else if (st.scheme[c] == DwaScheme::rle) {
                rle_raw += bytes;
            }
        }
        for (const auto& s : st.sets) {
            const uint64_t blocks = uint64_t((bc[s.ch[0]].nx + 7) / 8) * ((bc[s.ch[0]].ny + 7) / 8) * unsigned(s.comps);
            dc_count += blocks;
            ac_bound += blocks * 63;
        }
        if (f[DwaUnknownRaw] != unknown_raw || f[DwaRleRaw] != rle_raw || f[DwaDcCount] != dc_count || f[DwaAcCount] > ac_bound ||
            f[DwaRleUnpacked] > 2 * rle_raw + 2) {
            return DwaStatus::corrupt;
        }
        // the AC words come out of their packed bytes at most 516 a byte
        // (zlib: deflate's 1032 bytes a byte; OpenEXR's Huffman code fewer,
        // a run of 255 words in 9 bits at least), and 64 more: a count past
        // 516 times AcPacked and 64 cannot be in the block, and its buffers
        // (four bytes a word with the zlib copy) are not made for it. 63
        // words for each 8 x 8 block of a window of one line came to eight
        // times the block's samples, 12 GB from a file of 100 KB
        if (f[DwaAcCount] > 64 && (f[DwaAcCount] - 65) / 516 >= f[DwaAcPacked]) {
            return DwaStatus::corrupt;
        }
        // and they take no more than the block's bound: two bytes a word,
        // four with the zlib copy (Huffman, OpenEXR's default, needs none:
        // its AC words of a block of noise are about the block's samples).
        // Within a large AcPacked the count still came to 16 times the
        // block's samples for a window of one line
        if (f[DwaAcCount] > most / (f[DwaAcCompression] ? 4 : 2)) {
            return DwaStatus::too_large;
        }
        const uint64_t room = n - at;
        if (f[DwaUnknownPacked] > room || f[DwaAcPacked] > room || f[DwaDcPacked] > room || f[DwaRlePacked] > room ||
            f[DwaUnknownPacked] + f[DwaAcPacked] + f[DwaDcPacked] + f[DwaRlePacked] > room) {
            return DwaStatus::corrupt;
        }
        const uint8_t* unknown_at = in + at;
        const uint8_t* ac_at = unknown_at + f[DwaUnknownPacked];
        const uint8_t* dc_at = ac_at + f[DwaAcPacked];
        const uint8_t* rle_at = dc_at + f[DwaDcPacked];
        // AC: a word of 0xff00 past the end for each block that may start there
        const size_t ac_count = size_t(f[DwaAcCount]);
        st.ac.resize(ac_count + 64);
        std::fill(st.ac.begin() + ptrdiff_t(ac_count), st.ac.end(), uint16_t(0xff00));
        if (ac_count) {
            if (f[DwaAcCompression] == 0) {
                if (!huf_uncompress(ac_at, size_t(f[DwaAcPacked]), st.ac.data(), ac_count, st.huf)) {
                    return DwaStatus::corrupt;
                }
            } else {
                st.tmp.resize(2 * ac_count);
                if (!zlib_into(ac_at, size_t(f[DwaAcPacked]), st.tmp.data(), 2 * ac_count, inflate)) {
                    return DwaStatus::corrupt;
                }
                for (size_t i = 0; i < ac_count; ++i) {
                    st.ac[i] = le16(st.tmp.data() + 2 * i);
                }
            }
        }
        const size_t dc_n = size_t(dc_count);
        st.dc.resize(dc_n);
        if (dc_n) {
            st.tmp.resize(2 * dc_n);
            st.rle.resize(2 * dc_n);
            if (!zlib_into(dc_at, size_t(f[DwaDcPacked]), st.tmp.data(), 2 * dc_n, inflate)) {
                return DwaStatus::corrupt;
            }
            unpredict_and_join(st.tmp.data(), 2 * dc_n, st.rle.data());
            for (size_t i = 0; i < dc_n; ++i) {
                st.dc[i] = le16(st.rle.data() + 2 * i);
            }
        }
        if (rle_raw) {
            st.rle.resize(size_t(f[DwaRleUnpacked]));
            st.rle_raw.resize(size_t(rle_raw));
            if (!zlib_into(rle_at, size_t(f[DwaRlePacked]), st.rle.data(), st.rle.size(), inflate) ||
                !rle_decode(st.rle.data(), st.rle.size(), st.rle_raw.data(), st.rle_raw.size())) {
                return DwaStatus::corrupt;
            }
        }
        if (unknown_raw) {
            st.unknown.resize(size_t(unknown_raw));
            if (!zlib_into(unknown_at, size_t(f[DwaUnknownPacked]), st.unknown.data(), st.unknown.size(), inflate)) {
                return DwaStatus::corrupt;
            }
        }
        std::vector<size_t> offset;
        dwa_offsets(bc, offset);
        // the DCT channels
        const DwaTables& t = dwa_tables();
        size_t ac_pos = 0, dc_pos = 0;
        for (const auto& s : st.sets) {
            if (!dwa_dct_decode(s, bc, offset, words, st.ac.data(), ac_count, ac_pos, st.dc.data() + dc_pos, t)) {
                return DwaStatus::corrupt;
            }
            dc_pos += ((bc[s.ch[0]].nx + 7) / 8) * ((bc[s.ch[0]].ny + 7) / 8) * size_t(s.comps);
        }
        // RLE's byte planes and the rest as they are
        const uint8_t* rp_at = st.rle_raw.data();
        const uint8_t* up = st.unknown.data();
        for (size_t c = 0; c < bc.size(); ++c) {
            const size_t count = bc[c].nx * bc[c].ny, ts = type_size(bc[c].type);
            uint16_t* w = words + offset[c];
            if (st.scheme[c] == DwaScheme::rle) {
                if (ts == 2) {
                    for (size_t i = 0; i < count; ++i) {
                        w[i] = uint16_t(rp_at[i] | rp_at[count + i] << 8);
                    }
                } else {
                    for (size_t i = 0; i < count; ++i) {
                        w[2 * i] = uint16_t(rp_at[i] | rp_at[count + i] << 8);
                        w[2 * i + 1] = uint16_t(rp_at[2 * count + i] | rp_at[3 * count + i] << 8);
                    }
                }
                rp_at += count * ts;
            } else if (st.scheme[c] == DwaScheme::unknown) {
                const size_t nw = count * ts / 2;
                if constexpr (std::endian::native == std::endian::little) {
                    sgcl::detail::copy_bytes(w, up, 2 * nw);
                } else {
                    for (size_t i = 0; i < nw; ++i) {
                        w[i] = le16(up + 2 * i);
                    }
                }
                up += count * ts;
            }
        }
        return DwaStatus::ok;
    }

    uint16_t dwa_quantize(float v, float tol) noexcept {
        const float a = std::fabs(v);
        if (!(a > tol)) {
            return 0;
        }
        const uint16_t h = float_to_half(v);
        const uint16_t sign = uint16_t(h & 0x8000), mag = uint16_t(h & 0x7fff);
        if (mag >= 0x7c00) {
            return h;
        }
        // a step of 2^k units of the last place within 2·tol always has a
        // multiple within tol: start one above it
        const int e = std::max(int(mag >> 10), 1);
        const float ulp = std::bit_cast<float>(uint32_t(e + 102) << 23);
        const float ratio = 2.0f * tol / ulp;
        if (!(ratio >= 1.0f)) {
            return h;
        }
        int k = std::min(10, int(std::bit_cast<uint32_t>(ratio) >> 23) - 127 + 1);
        for (; k > 0; --k) {
            const uint32_t step = 1u << k;
            const uint32_t down = mag & ~(step - 1), up = down + step;
            const float ed = a - half_to_float(uint16_t(down));
            const float eu = up < 0x7c00 ? half_to_float(uint16_t(up)) - a : 1e30f;
            if (ed <= tol || eu <= tol) {
                return uint16_t(sign | (ed <= eu ? down : up));
            }
        }
        return h;
    }

    void dwa_rle_ac(const uint16_t (&q)[64], std::vector<uint16_t>& ac) {
        int z = 1;
        while (z < 64) {
            if (q[z] != 0) {
                ac.push_back(q[z]);
                ++z;
                continue;
            }
            int run = 1;
            while (z + run < 64 && q[z + run] == 0) {
                ++run;
            }
            if (run == 1) {
                ac.push_back(0);
            } else if (z + run == 64) {
                ac.push_back(0xff00);
            } else {
                ac.push_back(uint16_t(0xff00 | run));
            }
            z += run;
        }
    }

    void dwa_append_zlib(const uint8_t* p, size_t n, std::vector<uint8_t>& out, uint64_t& size) {
        const vector<byte> z = compress::zlib::compress(span<const byte>(reinterpret_cast<const byte*>(p), n), {.level = compress::level(4)});
        const size_t at = out.size();
        out.resize(at + z.size());
        sgcl::detail::copy_bytes(out.data() + at, z.data(), z.size());
        size = z.size();
    }

    bool dwa_encode(const uint16_t* words, const std::vector<BlockChannel>& bc, const std::vector<std::string_view>& names, float level,
                           std::vector<uint8_t>& out, DwaEncodeState& st) {
        const auto& rules = dwa_default_rules();
        dwa_classify(rules, names, bc, st.scheme, st.sets, &st.used);
        std::vector<size_t> offset;
        dwa_offsets(bc, offset);
        const DwaTables& t = dwa_tables();
        // the tolerances, natural order: the luma table for Y and lone
        // channels, the chroma one for Cb and Cr
        static constexpr uint8_t Luma[64] = {16, 11, 10, 16, 24,  40,  51,  61,  12, 12, 14, 19, 26,  58,  60,  55,
                                             14, 13, 16, 24, 40,  57,  69,  56,  14, 17, 22, 29, 51,  87,  80,  62,
                                             18, 22, 37, 56, 68,  109, 103, 77,  24, 35, 55, 64, 81,  104, 113, 92,
                                             49, 64, 78, 87, 103, 121, 120, 101, 72, 92, 95, 98, 112, 100, 103, 99};
        static constexpr uint8_t Chroma[64] = {17, 18, 24, 47, 99, 99, 99, 99, 18, 21, 26, 66, 99, 99, 99, 99, 24, 26, 56, 99, 99, 99,
                                               99, 99, 47, 66, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99,
                                               99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99};
        const float base = level / 100000.0f;
        float tol[2][64];
        for (int i = 0; i < 64; ++i) {
            tol[0][i] = base * float(Luma[i]) / 10.0f;
            tol[1][i] = base * float(Chroma[i]) / 17.0f;
        }
        st.ac.clear();
        size_t dc_total = 0;
        for (const auto& s : st.sets) {
            dc_total += ((bc[s.ch[0]].nx + 7) / 8) * ((bc[s.ch[0]].ny + 7) / 8) * size_t(s.comps);
        }
        st.dc.assign(dc_total, 0);
        size_t dc_pos = 0;
        for (const auto& s : st.sets) {
            const size_t nx = bc[s.ch[0]].nx, ny = bc[s.ch[0]].ny;
            const size_t bx = (nx + 7) / 8, by = (ny + 7) / 8, nb = bx * by;
            float blk[3][64];
            for (size_t yb = 0; yb < by; ++yb) {
                for (size_t xb = 0; xb < bx; ++xb) {
                    // the samples, the last line and column repeated past the edge
                    for (int k = 0; k < s.comps; ++k) {
                        const size_t c = s.ch[k];
                        const uint16_t* plane = words + offset[c];
                        const bool f32 = bc[c].type == 2;
                        for (size_t y = 0; y < 8; ++y) {
                            const size_t sy = std::min(yb * 8 + y, ny - 1);
                            for (size_t x = 0; x < 8; ++x) {
                                const size_t i = sy * nx + std::min(xb * 8 + x, nx - 1);
                                const uint16_t h = f32 ? float_to_half(std::bit_cast<float>(uint32_t(plane[2 * i]) | uint32_t(plane[2 * i + 1]) << 16)) : plane[i];
                                blk[k][8 * y + x] = half_to_float(t.to_nonlinear[h]);
                            }
                        }
                    }
                    if (s.comps == 3) {
                        for (int i = 0; i < 64; ++i) {
                            dwa_csc_forward(blk[0][i], blk[1][i], blk[2][i]);
                        }
                    }
                    const size_t bi = yb * bx + xb;
                    for (int k = 0; k < s.comps; ++k) {
                        dwa_fdct(blk[k], t.basis, t.basis_t);
                        const float* tl = tol[k == 0 ? 0 : 1];
                        uint16_t q[64];
                        for (int z = 0; z < 64; ++z) {
                            const int i = ZigZag[z];
                            q[z] = dwa_quantize(blk[k][i], tl[i]);
                        }
                        st.dc[dc_pos + size_t(k) * nb + bi] = q[0];
                        dwa_rle_ac(q, st.ac);
                    }
                }
            }
            dc_pos += nb * size_t(s.comps);
        }
        // the head, the rules of the channels there, then the streams
        uint64_t f[DwaFields] = {};
        f[DwaVersion] = 2;
        const size_t head = out.size();
        out.resize(head + DwaHeadSize);
        std::vector<uint8_t> rb;
        for (size_t r = 0; r < rules.size(); ++r) {
            if (!st.used[r]) {
                continue;
            }
            rb.insert(rb.end(), rules[r].suffix.begin(), rules[r].suffix.end());
            rb.push_back(0);
            rb.push_back(uint8_t(((rules[r].csc + 1) & 15) << 4 | (int(rules[r].scheme) & 3) << 2 | (rules[r].nocase ? 1 : 0)));
            rb.push_back(uint8_t(rules[r].type));
        }
        uint8_t size16[2];
        put16(size16, uint32_t(rb.size() + 2));
        out.insert(out.end(), size16, size16 + 2);
        out.insert(out.end(), rb.begin(), rb.end());
        // the rest: its samples channel after channel
        st.bytes.clear();
        for (size_t c = 0; c < bc.size(); ++c) {
            if (st.scheme[c] != DwaScheme::unknown) {
                continue;
            }
            const size_t nw = bc[c].nx * bc[c].ny * (type_size(bc[c].type) / 2);
            const size_t at = st.bytes.size();
            st.bytes.resize(at + 2 * nw);
            for (size_t i = 0; i < nw; ++i) {
                put16(st.bytes.data() + at + 2 * i, words[offset[c] + i]);
            }
        }
        f[DwaUnknownRaw] = st.bytes.size();
        if (!st.bytes.empty()) {
            dwa_append_zlib(st.bytes.data(), st.bytes.size(), out, f[DwaUnknownPacked]);
        }
        f[DwaAcCount] = st.ac.size();
        if (!st.ac.empty()) {
            const size_t before = out.size();
            if (!huf_compress(st.ac.data(), st.ac.size(), out, st.huf)) {
                return false;
            }
            f[DwaAcPacked] = out.size() - before;
        }
        f[DwaDcCount] = st.dc.size();
        if (!st.dc.empty()) {
            st.bytes.resize(2 * st.dc.size());
            for (size_t i = 0; i < st.dc.size(); ++i) {
                put16(st.bytes.data() + 2 * i, st.dc[i]);
            }
            st.tmp.resize(st.bytes.size());
            predict_and_split(st.bytes.data(), st.bytes.size(), st.tmp.data());
            dwa_append_zlib(st.tmp.data(), st.tmp.size(), out, f[DwaDcPacked]);
        }
        // RLE: each channel's byte planes
        st.bytes.clear();
        for (size_t c = 0; c < bc.size(); ++c) {
            if (st.scheme[c] != DwaScheme::rle) {
                continue;
            }
            const size_t count = bc[c].nx * bc[c].ny, ts = type_size(bc[c].type);
            const size_t at = st.bytes.size();
            st.bytes.resize(at + count * ts);
            uint8_t* p = st.bytes.data() + at;
            const uint16_t* w = words + offset[c];
            for (size_t i = 0; i < count; ++i) {
                for (size_t b = 0; b < ts; ++b) {
                    const uint16_t word = w[i * (ts / 2) + b / 2];
                    p[b * count + i] = uint8_t(b & 1 ? word >> 8 : word);
                }
            }
        }
        f[DwaRleRaw] = st.bytes.size();
        if (!st.bytes.empty()) {
            st.tmp.resize(st.bytes.size() + st.bytes.size() / 127 + 2);
            st.tmp.resize(rle_encode(st.bytes.data(), st.bytes.size(), st.tmp.data()));
            f[DwaRleUnpacked] = st.tmp.size();
            dwa_append_zlib(st.tmp.data(), st.tmp.size(), out, f[DwaRlePacked]);
        }
        f[DwaAcCompression] = 0;   // PIZ's Huffman code
        for (int k = 0; k < DwaFields; ++k) {
            put32(out.data() + head + 8 * k, uint32_t(f[k]));
            put32(out.data() + head + 8 * k + 4, uint32_t(f[k] >> 32));
        }
        return true;
    }
}
