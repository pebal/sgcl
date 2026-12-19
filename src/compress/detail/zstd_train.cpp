//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/compress/detail/zstd_train.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/compress/detail/zstd_block_encode.h>
#include <sgcl/compress/detail/zstd_decode.h>
#include <sgcl/compress/detail/zstd_encode.h>
#include <sgcl/compress/detail/zstd_entropy.h>
#include <sgcl/compress/detail/zstd_match.h>
#include <sgcl/compress/detail/zstd_params.h>
#include <sgcl/compress/detail/zstd_train.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/crypto/random.h>

#include <algorithm>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <iterator>
#include <memory>
#include <vector>

namespace sgcl::inline v1::compress::detail {
    ZstdCover::ZstdCover(const ZstdSamples& s, size_t first, size_t last, unsigned d) noexcept
    : _s(s), _begin(s.start(first)), _end(last ? s.ends[last - 1] : 0), _d(d) {
        const size_t n = _end - _begin;
        // the counts' table: four entries a position, at most 2^20 (a
        // few samples' d-mers need no table of a million)
        _bits = std::clamp<unsigned>(unsigned(std::bit_width(n)) + 2, 10, ZstdTrainHashLog);
        _hash.assign(n, None);
        _counts.assign(size_t(1) << _bits, 0);
        for (size_t i = first; i < last; ++i) {
            const size_t a = s.start(i), b = s.ends[i];
            for (size_t p = a; p + d <= b; ++p) {
                const uint32_t h = zstd_dmer_hash(s.bytes.data() + p, d, _bits);
                _hash[p - _begin] = h;
                ++_counts[h];
            }
        }
    }

    auto ZstdCover::content(size_t size, unsigned k) const noexcept -> std::vector<uint8_t> {
        std::vector<uint32_t> counts = _counts;   // spent as segments are taken
        std::vector<uint16_t> in_window(size_t(1) << _bits, 0);
        const size_t n = _end - _begin;
        std::vector<uint8_t> out(size);
        size_t tail = size;   // filled from here to the end
        if (n < k || k < _d) {
            // the samples are shorter than a segment: all of them, last bytes first
            const size_t take = std::min(n, size);
            sgcl::detail::copy_bytes(out.data(), _s.bytes.data() + _end - take, take);
            out.resize(take);
            return out;
        }
        const size_t segments = std::max<size_t>(1, size / k);
        const size_t epochs = std::max<size_t>(1, std::min(segments, n / k));
        const size_t epoch_size = n / epochs;
        size_t idle = 0;   // epochs in a row that gave nothing
        for (size_t e = 0; tail > 0 && idle < epochs; e = (e + 1) % epochs) {
            const size_t a = e * epoch_size;
            const size_t b = e + 1 == epochs ? n : a + epoch_size;
            size_t best_at = 0, best_end = 0;
            uint64_t best = 0;
            _best_segment(counts, in_window, a, b, k, best_at, best_end, best);
            if (best == 0) {
                ++idle;
                continue;
            }
            idle = 0;
            // its d-mers spent
            for (size_t p = best_at; p + _d <= best_end; ++p) {
                if (_hash[p] != None) {
                    counts[_hash[p]] = 0;
                }
            }
            const size_t len = std::min(best_end - best_at, tail);
            tail -= len;
            // the segment's last bytes when it does not fit whole
            sgcl::detail::copy_bytes(out.data() + tail, _s.bytes.data() + _begin + best_end - len, len);
        }
        out.erase(out.begin(), out.begin() + std::ptrdiff_t(tail));
        return out;
    }

    void ZstdCover::_best_segment(const std::vector<uint32_t>& counts, std::vector<uint16_t>& in_window, size_t a, size_t b, unsigned k, size_t& best_at,
                       size_t& best_end, uint64_t& best) const noexcept {
        const size_t span = k - _d + 1;   // d-mers starting in a segment of k bytes
        uint64_t score = 0;
        best = 0;
        auto add = [&](size_t p) noexcept {
            const uint32_t h = _hash[p];
            if (h != None && in_window[h]++ == 0) {
                score += counts[h];
            }
        };
        auto drop = [&](size_t p) noexcept {
            const uint32_t h = _hash[p];
            if (h != None && --in_window[h] == 0) {
                score -= counts[h];
            }
        };
        if (b < a + k) {
            return;
        }
        const size_t last = b - _d;   // the last d-mer that starts in the epoch and ends in it
        size_t from = a;
        for (size_t p = a; p <= last; ++p) {
            add(p);
            if (p - from + 1 > span) {
                drop(from);
                ++from;
            }
            if (p - from + 1 == span && score > best) {
                best = score;
                best_at = from;
            }
        }
        for (; from <= last; ++from) {   // the window emptied for the next epoch
            drop(from);
        }
        if (!best) {
            return;
        }
        // trimmed: the d-mers at the ends that are worth nothing
        size_t s = best_at, t = best_at + span;   // d-mers [s, t)
        while (s < t && (_hash[s] == None || counts[_hash[s]] == 0)) {
            ++s;
        }
        while (t > s && (_hash[t - 1] == None || counts[_hash[t - 1]] == 0)) {
            --t;
        }
        best_at = s;
        best_end = t > s ? t - 1 + _d : s;
    }

    ZstdSampleRunner::ZstdSampleRunner(const uint8_t* content, size_t size, const ZstdSamples& s, size_t first, size_t last, int level) noexcept
    : _s(s), _first(first), _last(last), _ds(size) {
        size_t longest = 0;
        for (size_t i = first; i < last; ++i) {
            longest = std::max(longest, s.ends[i] - s.start(i));
        }
        _params = zstd_params(level, uint64_t(size + longest), 0);
        _engine.reset(new ZstdEngine);
        _engine->matcher.configure(_params);
        _buffer.reset(new uint8_t[size + longest + 8 + ZstdOutSlack]);
        sgcl::detail::copy_bytes(_buffer.get(), content, size);
        _origin = {_buffer.get(), 1};   // index 0 is no position
        _engine->matcher.load(_origin, _buffer.get() + size);
        if (_engine->matcher.restorable()) {
            _saved.reset(new ZstdMatcher);
            _engine->matcher.copy_to(*_saved);
        }
    }

    size_t ZstdSampleRunner::measure(const ZstdDictionaryData& d) noexcept {
        size_t total = 0;
        std::vector<uint8_t> out;
        // the state the dictionary starts each sample from, its encoders
        // built once and copied (building them for each sample was
        // two thirds of a training)
        std::unique_ptr<ZstdEncodeState> start(new ZstdEncodeState);
        zstd_state_from_dictionary(d, *start);
        for (size_t i = _first; i < _last; ++i) {
            const size_t a = _s.start(i), n = _s.ends[i] - a;
            uint8_t* src = _place(a, n);
            _engine->state = *start;
            _engine->next = _origin.of(src);
            for (size_t at = 0; at < n || at == 0;) {
                const size_t k = std::min(n - at, ZstdBlockMax);
                out.clear();
                _engine->compress(out, _origin, src + at, k, at + k == n);
                total += out.size();
                at += k;
                if (k == 0) {
                    break;
                }
            }
            _done(src, n);
        }
        return total;
    }

    uint8_t* ZstdSampleRunner::_place(size_t a, size_t n) noexcept {
        uint8_t* src = _buffer.get() + _ds;
        sgcl::detail::copy_bytes(src, _s.bytes.data() + a, n);
        std::memset(src + n, 0, 8);
        if (!_saved) {
            _engine->matcher.reset();
            _engine->matcher.load(_origin, src);
        }
        return src;
    }

    std::vector<uint8_t> zstd_finish_dictionary(const std::vector<uint8_t>& content, const ZstdSamples& s, size_t first, size_t last, int level,
                                                       uint32_t id) noexcept {
        uint32_t lit[256], ll[36], ml[53], of[32];
        std::fill(std::begin(lit), std::end(lit), 1u);   // every symbol once more than seen
        std::fill(std::begin(ll), std::end(ll), 1u);
        std::fill(std::begin(ml), std::end(ml), 1u);
        std::fill(std::begin(of), std::end(of), 1u);
        ZstdSampleRunner runner(content.data(), content.size(), s, first, last, level);
        runner.each([&](const ZstdSequence* seqs, size_t count, const uint8_t* literals, size_t lit_count) noexcept {
            for (size_t i = 0; i < lit_count; ++i) {
                ++lit[literals[i]];
            }
            for (size_t i = 0; i < count; ++i) {
                ++ll[zstd_ll_code(seqs[i].literals)];
                ++ml[zstd_ml_code(seqs[i].length - 3)];
                ++of[31 - std::countl_zero(seqs[i].value)];
            }
        });
        std::vector<uint8_t> out;
        out.reserve(content.size() + 1024);
        auto put32 = [&](uint32_t v) {
            for (int i = 0; i < 4; ++i) {
                out.push_back(uint8_t(v >> (8 * i)));
            }
        };
        put32(ZstdDictionaryMagic);
        put32(id);
        // the literals' Huffman tree (a description of 255 weights must fit
        // in 128 bytes: counts too far apart are brought nearer until it does)
        uint8_t lengths[256];
        uint8_t table[256];
        size_t h = 0;
        // the most frequent literal and the two least frequent
        size_t most = 0, least[2] = {0, 1};
        if (lit[1] < lit[0]) {
            least[0] = 1;
            least[1] = 0;
        }
        for (size_t i = 0; i < 256; ++i) {
            most = lit[i] > lit[most] ? i : most;
            if (i >= 2 && lit[i] < lit[least[1]]) {
                if (lit[i] < lit[least[0]]) {
                    least[1] = least[0];
                    least[0] = i;
                } else {
                    least[1] = i;
                }
            }
        }
        if (most == least[0] || most == least[1]) {   // every count the same
            most = least[0] == 2 || least[1] == 2 ? 3 : 2;
        }
        for (int tries = 0; tries < 16 && !h; ++tries) {
            const unsigned bits = huf_lengths(lit, 256, 11, lengths);
            h = huf_write_table(lengths, 256, bits, table);
            for (auto& c : lit) {
                c = c / 2 + 1;
            }
        }
        if (!h) {
            // the counts brought so near that every weight is the same (one
            // weight FSE cannot code, 255 of them too many for four bits
            // each): the most frequent literal 7 bits, the two least
            // frequent 9, the rest 8 (2 + 2 * 1/2 + 253 of 256), whose
            // weights always fit
            std::fill(std::begin(lengths), std::end(lengths), uint8_t(8));
            lengths[most] = 7;
            lengths[least[0]] = 9;
            lengths[least[1]] = 9;
            h = huf_write_table(lengths, 256, 9, table);
        }
        out.insert(out.end(), table, table + h);
        // the three FSE tables: offsets, match lengths, literal lengths
        auto fse = [&](const uint32_t* counts, unsigned symbols, unsigned log) {
            uint64_t total = 0;
            for (unsigned i = 0; i < symbols; ++i) {
                total += counts[i];
            }
            FseCounts c;
            fse_normalize(counts, symbols, total, log, c);
            uint8_t desc[512];
            const size_t k = fse_write_counts(c, desc);
            out.insert(out.end(), desc, desc + k);
        };
        fse(of, 32, 8);
        fse(ml, 53, 9);
        fse(ll, 36, 9);
        put32(1);
        put32(4);
        put32(8);
        out.insert(out.end(), content.begin(), content.end());
        return out;
    }
}

namespace sgcl::inline v1::compress::detail {
    void ZstdSampleRunner::_done(const uint8_t* src, size_t n) noexcept {
        if (_saved) {
            _engine->matcher.restore(*_saved, src, src + n);
        }
    }

    uint32_t zstd_random_dictionary_id() noexcept {
        uint32_t r = 0;
        crypto::random::fill(span<byte>(reinterpret_cast<byte*>(&r), sizeof r));
        return 32768 + r % ((uint32_t(1) << 31) - 32768);
    }
}
