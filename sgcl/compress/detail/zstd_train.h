//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/compress/detail/match_count.h>
#include <sgcl/compress/detail/zstd_block_encode.h>
#include <sgcl/compress/detail/zstd_encode.h>
#include <sgcl/compress/detail/zstd_decode.h>
#include <sgcl/compress/detail/zstd_match.h>
#include <sgcl/compress/detail/zstd_params.h>
#include <sgcl/core/detail/os.h>

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <memory>
#include <vector>

// A dictionary of zstd's format trained on samples (RFC 8878 §5 for the
// format). The content is chosen by the cover algorithm of Liao, Petri,
// Moffat and Wirth ("Effective Construction of Relative Lempel-Ziv
// Dictionaries", WWW 2016), in its hashed form: every d-mer (d bytes that
// stay inside one sample) of the samples counted in a table of 2^20
// entries by a hash of it; the samples cut into epochs, one for each
// segment of k bytes the dictionary holds; in each epoch the segment whose
// distinct d-mers have the largest counts taken (a window of k bytes slid
// over it, a d-mer's count added when it enters the window and taken away
// when the last copy of it leaves), its ends trimmed of d-mers no other
// place has, its d-mers' counts spent so that no second segment takes the
// same bytes. The dictionary is filled from its end, the first segment
// last: the bytes nearest the data are the ones a match finds closest.
//
// The entropy tables are counted from the samples themselves, compressed
// with the content as their history by the module's own match finder at
// the level asked: the literals' bytes, and the codes of the literal
// lengths, the match lengths and the offsets, every symbol once more than
// it was seen, so that a table codes any data; normalized and written as a
// compressed block writes its tables. The repeat offsets are the format's
// first ones, 1, 4 and 8, so the content keeps 8 bytes at least.
//
// When k is not given, the algorithm runs for 5 values of k from 50 to
// 2000 (50, 537, 1024, 1511, 1998) with the d given on three quarters of
// the samples, each content made a whole dictionary and the other quarter
// compressed with it, and the smallest total wins (a shorter form of the
// search zstd --train makes, which also tries d of 6 and 8).
namespace sgcl::inline v1::compress::detail {
    inline constexpr unsigned ZstdTrainHashLog = 20;

    // The samples one after another, with 8 bytes of zeros after the last
    // (the hash reads 8 bytes at a d-mer), and where each one ends
    struct ZstdSamples {
        std::vector<uint8_t> bytes;
        std::vector<size_t> ends;   // the end of sample i

        size_t total() const noexcept {
            return ends.empty() ? 0 : ends.back();
        }

        size_t start(size_t i) const noexcept {
            return i ? ends[i - 1] : 0;
        }
    };

    SGCL_INLINE_HOT uint32_t zstd_dmer_hash(const uint8_t* p, unsigned d, unsigned bits = ZstdTrainHashLog) noexcept {
        uint64_t v = zstd_read64(p);
        if (d < 8) {
            v &= (uint64_t(1) << (8 * d)) - 1;
        }
        return uint32_t((v * 0x9E3779B185EBCA87ull) >> (64 - bits));
    }

    // The content of a dictionary of at most `size` bytes chosen from the
    // samples [first, last) by d-mers of d bytes and segments of k
    class ZstdCover {
    public:
        static constexpr uint32_t None = UINT32_MAX;

        // The d-mers' hashes at every position (None where a d-mer would
        // leave its sample) and their counts
        SGCL_API ZstdCover(const ZstdSamples& s, size_t first, size_t last, unsigned d) noexcept;

        SGCL_API std::vector<uint8_t> content(size_t size, unsigned k) const noexcept;

    private:
        // The best segment of k bytes in [a, b): the one whose distinct
        // d-mers' counts sum highest, its ends trimmed of d-mers counted 0
        SGCL_API void _best_segment(const std::vector<uint32_t>& counts, std::vector<uint16_t>& in_window, size_t a, size_t b, unsigned k, size_t& best_at,
                           size_t& best_end, uint64_t& best) const noexcept;

        const ZstdSamples& _s;
        size_t _begin;
        size_t _end;
        unsigned _d;
        unsigned _bits = ZstdTrainHashLog;   // the counts' table: 2^_bits
        std::vector<uint32_t> _hash;     // by position from _begin
        std::vector<uint32_t> _counts;   // by hash
    };

    // The samples compressed against a dictionary's content, one after
    // another and each alone: the content loaded into the match finder
    // once, a sample copied after it, parsed (and, for a measure, written
    // as a block), and the tables put back as they were after the load —
    // the slots the sample's positions wrote, not all of them (fast and
    // dfast; the other strategies load the content again for each sample)
    class ZstdSampleRunner {
    public:
        SGCL_API ZstdSampleRunner(const uint8_t* content, size_t size, const ZstdSamples& s, size_t first, size_t last, int level) noexcept;

        // Each sample's sequences and literals given to f(seqs, count, literals, lit_count)
        template<class F>
        void each(F f) noexcept {
            for (size_t i = _first; i < _last; ++i) {
                const size_t a = _s.start(i), n = _s.ends[i] - a;
                if (n == 0) {
                    continue;
                }
                uint8_t* src = _place(a, n);
                uint32_t rep[3] = {1, 4, 8};
                for (size_t at = 0; at < n;) {
                    const size_t k = std::min(n - at, ZstdBlockMax);
                    _engine->reserve(k);
                    ZstdSink sink {_engine->seqs.get(), _engine->literals.get()};
                    _engine->matcher.parse(_origin, src + at, k, rep, sink);
                    f(_engine->seqs.get(), size_t(sink.seq - _engine->seqs.get()), _engine->literals.get(), size_t(sink.lit - _engine->literals.get()));
                    at += k;
                }
                _done(src, n);
            }
        }

        // The bytes of the samples' blocks compressed with the dictionary d
        // (its tables and offsets the state each starts from): what a frame
        // of each holds but its header and checksum
        SGCL_API size_t measure(const ZstdDictionaryData& d) noexcept;

    private:
        SGCL_API uint8_t* _place(size_t a, size_t n) noexcept;

        SGCL_API void _done(const uint8_t* src, size_t n) noexcept;

        const ZstdSamples& _s;
        size_t _first;
        size_t _last;
        size_t _ds;
        ZstdParams _params {};
        std::unique_ptr<ZstdEngine> _engine;
        std::unique_ptr<ZstdMatcher> _saved;
        std::unique_ptr<uint8_t[]> _buffer;
        MatchOrigin _origin;   // the buffer's first byte, the position 1 (0 is no position)
    };

    // The dictionary of `content`: its entropy tables counted from the
    // samples [first, last) compressed with it at `level`
    SGCL_API std::vector<uint8_t> zstd_finish_dictionary(const std::vector<uint8_t>& content, const ZstdSamples& s, size_t first, size_t last, int level,
                                                       uint32_t id) noexcept;

    // A random id in [32768, 2^31), as zstd picks one: the ids below are
    // for registered dictionaries
    SGCL_API uint32_t zstd_random_dictionary_id() noexcept;
}
