//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/compress/detail/zstd_entropy.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/compress/detail/zstd_entropy.h>
#include <sgcl/core/detail/bytes.h>

#include <algorithm>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <iterator>

namespace sgcl::inline v1::compress::detail {
    size_t fse_read_counts(const uint8_t* p, size_t n, FseCounts& out, unsigned max_symbols, unsigned max_log) noexcept {
        if (n == 0) {
            return 0;
        }
        // a bit reader forward, little-endian, over the bytes with zeros
        // past them: a word from the byte of the first bit (count <= 16)
        auto bits = [&](size_t at, int count) noexcept -> unsigned {
            const size_t byte_at = at >> 3;
            uint64_t word = 0;
            if (byte_at + 8 <= n) {
                std::memcpy(&word, p + byte_at, 8);
                if constexpr (std::endian::native == std::endian::big) {
                    word = __builtin_bswap64(word);
                }
            } else {
                for (size_t i = byte_at; i < n; ++i) {
                    word |= uint64_t(p[i]) << (8 * (i - byte_at));
                }
            }
            return unsigned(word >> (at & 7)) & ((1u << count) - 1);
        };
        size_t at = 0;
        const unsigned log = bits(0, 4) + 5;
        at = 4;
        if (log > max_log) {
            return 0;
        }
        out.log = log;
        int remaining = (1 << log) + 1;
        int threshold = 1 << log;
        int nbits = int(log) + 1;
        unsigned symbol = 0;
        bool previous_zero = false;
        while (remaining > 1 && symbol < max_symbols) {
            if (previous_zero) {
                // zeros repeated: 2-bit counts, a 3 meaning three more and another count
                unsigned repeat;
                do {
                    repeat = bits(at, 2);
                    at += 2;
                    for (unsigned i = 0; i < repeat; ++i) {
                        if (symbol >= max_symbols) {
                            return 0;
                        }
                        out.count[symbol++] = 0;
                    }
                    if (at > n * 8) {
                        return 0;
                    }
                } while (repeat == 3);
                previous_zero = false;
                if (symbol >= max_symbols) {
                    break;
                }
            }
            const int max = 2 * threshold - 1 - remaining;
            const unsigned low = bits(at, nbits - 1);
            int value;
            if (int(low) < max) {
                value = int(low);
                at += size_t(nbits - 1);
            } else {
                value = int(bits(at, nbits));
                at += size_t(nbits);
                if (value >= threshold) {
                    value -= max;
                }
            }
            const int count = value - 1;
            remaining -= count < 0 ? -count : count;
            out.count[symbol++] = int16_t(count);
            previous_zero = count == 0;
            while (remaining < threshold) {
                --nbits;
                threshold >>= 1;
            }
            if (at > n * 8) {
                return 0;
            }
        }
        if (remaining != 1) {
            return 0;
        }
        out.symbols = symbol;
        for (unsigned s = symbol; s < 256; ++s) {
            out.count[s] = 0;
        }
        return (at + 7) >> 3;
    }

    bool fse_build_decoder(const FseCounts& c, FseEntry* table) noexcept {
        const unsigned size = 1u << c.log;
        const unsigned mask = size - 1;
        unsigned high = size - 1;
        uint16_t next[256];
        for (unsigned s = 0; s < c.symbols; ++s) {
            if (c.count[s] == -1) {
                table[high--].symbol = uint8_t(s);
                next[s] = 1;
            } else {
                next[s] = uint16_t(c.count[s]);
            }
        }
        const unsigned step = (size >> 1) + (size >> 3) + 3;
        unsigned position = 0;
        for (unsigned s = 0; s < c.symbols; ++s) {
            for (int i = 0; i < c.count[s]; ++i) {
                table[position].symbol = uint8_t(s);
                do {
                    position = (position + step) & mask;
                } while (position > high);
            }
        }
        if (position != 0) {
            return false;   // the counts do not fill the table
        }
        for (unsigned u = 0; u < size; ++u) {
            const unsigned s = table[u].symbol;
            const unsigned x = next[s]++;
            const int bits = int(c.log) - (31 - std::countl_zero(uint32_t(x)));
            table[u].bits = uint8_t(bits);
            table[u].next = uint16_t((x << bits) - size);
        }
        return true;
    }

    bool huf_build_decoder(const uint8_t* weights, unsigned n, HufTable& t) noexcept {
        if (n == 0 || n > 255) {
            return false;
        }
        uint32_t total = 0;
        for (unsigned i = 0; i < n; ++i) {
            if (weights[i] > 11) {
                return false;
            }
            if (weights[i]) {
                total += uint32_t(1) << (weights[i] - 1);
            }
        }
        if (total == 0) {
            return false;
        }
        const unsigned max_bits = 32 - std::countl_zero(total);   // the power of two above total
        if (max_bits > 11) {
            return false;
        }
        const uint32_t rest = (uint32_t(1) << max_bits) - total;
        if (rest & (rest - 1)) {
            return false;   // not a power of two
        }
        uint8_t w[256];
        sgcl::detail::copy_bytes(w, weights, n);
        w[n] = uint8_t(std::countr_zero(rest) + 1);
        const unsigned symbols = n + 1;
        // the entries, by weight from 1 up and by symbol within a weight:
        // where each weight's entries begin, from how many symbols have it,
        // then each symbol's 2^(w-1) entries at its weight's next place
        // (four at a time as one word from four on)
        unsigned start[13] = {};
        for (unsigned s = 0; s < symbols; ++s) {
            ++start[w[s]];
        }
        unsigned at = 0;
        for (unsigned weight = 1; weight <= max_bits; ++weight) {
            const unsigned k = start[weight];
            start[weight] = at;
            at += k << (weight - 1);
        }
        if (at != (1u << max_bits)) {
            return false;
        }
        HufEntry* const e = t.entry;
        for (unsigned s = 0; s < symbols; ++s) {
            const unsigned weight = w[s];
            if (weight == 0) {
                continue;
            }
            const HufEntry en {uint8_t(s), uint8_t(max_bits + 1 - weight)};
            HufEntry* const o = e + start[weight];
            const unsigned span = 1u << (weight - 1);
            start[weight] += span;
            if (span < 4) {
                o[0] = en;
                o[span - 1] = en;
            } else {
                uint16_t half;
                std::memcpy(&half, &en, 2);
                const uint64_t word = 0x0001000100010001ull * half;
                for (unsigned k = 0; k < span; k += 4) {
                    std::memcpy(o + k, &word, 8);
                }
            }
        }
        t.max_bits = max_bits;
        t.valid = true;
        return true;
    }

    size_t huf_read_table(const uint8_t* p, size_t n, HufTable& t) noexcept {
        if (n == 0) {
            return 0;
        }
        uint8_t weights[256];
        unsigned count = 0;
        const unsigned head = p[0];
        size_t used;
        if (head >= 128) {
            // direct: 4 bits a weight, the high nibble first
            count = head - 127;
            used = 1 + (count + 1) / 2;
            if (used > n) {
                return 0;
            }
            for (unsigned i = 0; i < count; ++i) {
                const uint8_t b = p[1 + i / 2];
                weights[i] = i & 1 ? b & 15 : b >> 4;
            }
        } else {
            // FSE: a description of accuracy 6 at most, then two states taking turns
            used = 1 + head;
            if (used > n || head == 0) {
                return 0;
            }
            FseCounts c;
            const size_t h = fse_read_counts(p + 1, head, c, 255, 6);
            if (!h || h > head) {
                return 0;
            }
            FseEntry table[64];
            if (!fse_build_decoder(c, table)) {
                return 0;
            }
            ZstdBitReader r;
            if (!r.open(p + 1 + h, p + 1 + head)) {
                return 0;
            }
            unsigned s1 = unsigned(r.read(int(c.log)));
            unsigned s2 = unsigned(r.read(int(c.log)));
            for (;;) {
                if (count >= 255) {
                    return 0;
                }
                r.refill();
                weights[count++] = table[s1].symbol;
                s1 = table[s1].next + unsigned(r.read(table[s1].bits));
                if (r.overflowed()) {
                    if (count >= 255) {
                        return 0;
                    }
                    weights[count++] = table[s2].symbol;
                    break;
                }
                if (count >= 255) {
                    return 0;
                }
                weights[count++] = table[s2].symbol;
                s2 = table[s2].next + unsigned(r.read(table[s2].bits));
                if (r.overflowed()) {
                    if (count >= 255) {
                        return 0;
                    }
                    weights[count++] = table[s1].symbol;
                    break;
                }
            }
        }
        if (!huf_build_decoder(weights, count, t)) {
            return 0;
        }
        return used;
    }

    unsigned fse_choose_log(size_t total, unsigned max_symbol, unsigned max_log) noexcept {
        const unsigned from_events = total > 1 ? unsigned(63 - std::countl_zero(uint64_t(total - 1))) - 1 : 1;
        const unsigned for_symbols = unsigned(31 - std::countl_zero(uint32_t(max_symbol | 1))) + 2;
        const unsigned least = std::min(total > 1 ? unsigned(63 - std::countl_zero(uint64_t(total - 1))) + 1 : 1u, for_symbols);
        unsigned log = std::min(max_log, from_events);
        log = std::max(log, least);
        return std::clamp(log, 5u, max_log);
    }

    void fse_normalize(const uint32_t* counts, unsigned symbols, uint64_t total, unsigned log, FseCounts& out) noexcept {
        const int64_t size = int64_t(1) << log;
        int64_t sum = 0;
        uint64_t remainder[256];
        for (unsigned s = 0; s < 256; ++s) {
            out.count[s] = 0;
        }
        for (unsigned s = 0; s < symbols; ++s) {
            if (!counts[s]) {
                remainder[s] = 0;
                continue;
            }
            const uint64_t scaled = uint64_t(counts[s]) << log;
            int64_t share = int64_t(scaled / total);
            remainder[s] = scaled % total;
            if (share < 1) {
                share = 1;
                remainder[s] = 0;
            }
            out.count[s] = int16_t(share);
            sum += share;
        }
        while (sum < size) {   // the largest remainders take one more each
            unsigned best = 0;
            uint64_t r = 0;
            bool found = false;
            for (unsigned s = 0; s < symbols; ++s) {
                if (out.count[s] > 0 && (!found || remainder[s] > r)) {
                    best = s;
                    r = remainder[s];
                    found = true;
                }
            }
            ++out.count[best];
            remainder[best] = 0;
            ++sum;
        }
        while (sum > size) {   // the largest shares give one back
            unsigned best = 0;
            for (unsigned s = 0; s < symbols; ++s) {
                if (out.count[s] > out.count[best]) {
                    best = s;
                }
            }
            --out.count[best];
            --sum;
        }
        unsigned last = 0;
        for (unsigned s = 0; s < symbols; ++s) {
            if (out.count[s]) {
                last = s + 1;
            }
        }
        out.symbols = last;
        out.log = log;
    }

    size_t fse_write_counts(const FseCounts& c, uint8_t* out) noexcept {
        uint64_t acc = c.log - 5;
        int bits = 4;
        size_t n = 0;
        auto put = [&](uint64_t v, int count) noexcept {
            acc |= v << bits;
            bits += count;
            while (bits >= 8) {
                out[n++] = uint8_t(acc);
                acc >>= 8;
                bits -= 8;
            }
        };
        int remaining = (1 << c.log) + 1;
        int threshold = 1 << c.log;
        int nbits = int(c.log) + 1;
        unsigned s = 0;
        while (remaining > 1) {
            const int count = c.count[s];
            const int value = count + 1;
            const int max = 2 * threshold - 1 - remaining;
            if (value < max) {
                put(uint64_t(value), nbits - 1);
            } else if (value < threshold) {
                put(uint64_t(value), nbits);
            } else {
                put(uint64_t(value + max), nbits);
            }
            remaining -= count < 0 ? -count : count;
            ++s;
            if (count == 0) {
                // the zeros after it, in 2-bit counts, 3 meaning more follow
                unsigned zeros = 0;
                while (s + zeros < c.symbols && c.count[s + zeros] == 0) {
                    ++zeros;
                }
                s += zeros;
                while (zeros >= 3) {
                    put(3, 2);
                    zeros -= 3;
                }
                put(zeros, 2);
            }
            while (remaining < threshold) {
                --nbits;
                threshold >>= 1;
            }
        }
        if (bits > 0) {
            out[n++] = uint8_t(acc);
        }
        return n;
    }

    void FseEncoder::build(const FseEntry* table, unsigned table_log) noexcept {
        log = table_log;
        size = 1u << table_log;
        std::fill(std::begin(count), std::end(count), uint16_t(0));
        for (unsigned u = 0; u < size; ++u) {
            ++count[table[u].symbol];
        }
        unsigned at = 0;
        for (unsigned sym = 0; sym < 256; ++sym) {
            first[sym] = uint16_t(at);
            const unsigned c = count[sym];
            at += c;
            if (c == 0) {
                delta_bits[sym] = 0;
                delta_state[sym] = 0;
                continue;
            }
            const unsigned most = c == 1 ? log + 1 : log - (31 - unsigned(std::countl_zero(uint32_t(c - 1))));
            const uint32_t threshold = c == 1 ? 2u << log : c << most;
            delta_bits[sym] = (most << 16) - threshold;
            delta_state[sym] = int32_t(first[sym]) - int32_t(c);
        }
        uint16_t next[256];
        for (unsigned sym = 0; sym < 256; ++sym) {
            next[sym] = first[sym];
        }
        for (unsigned u = 0; u < size; ++u) {
            states[next[table[u].symbol]++] = uint16_t(u + size);
        }
    }

    void huf_codes(const uint8_t* lengths, unsigned symbols, unsigned max_bits, uint16_t* codes) noexcept {
        unsigned at = 0;
        for (unsigned weight = 1; weight <= max_bits; ++weight) {
            const unsigned length = max_bits + 1 - weight;
            for (unsigned s = 0; s < symbols; ++s) {
                if (lengths[s] == length) {
                    codes[s] = uint16_t(at >> (weight - 1));
                    at += 1u << (weight - 1);
                }
            }
        }
    }

    size_t huf_write_table(const uint8_t* lengths, unsigned symbols, unsigned max_bits, uint8_t* out) noexcept {
        unsigned last = 0;
        for (unsigned s = 0; s < symbols; ++s) {
            if (lengths[s]) {
                last = s;
            }
        }
        uint8_t weights[256];
        for (unsigned s = 0; s < last; ++s) {
            weights[s] = lengths[s] ? uint8_t(max_bits + 1 - lengths[s]) : 0;
        }
        const unsigned n = last;   // weights written
        // the FSE form
        size_t fse = 0;
        uint8_t fse_out[256];
        if (n >= 2) {
            uint32_t counts[13] = {};
            unsigned top = 0;
            unsigned distinct = 0;
            for (unsigned i = 0; i < n; ++i) {
                distinct += counts[weights[i]]++ == 0;
                top = std::max<unsigned>(top, weights[i]);
            }
            if (distinct >= 2) {
                FseCounts c;
                const unsigned log = std::min(6u, std::max(5u, fse_choose_log(n, top, 6)));
                fse_normalize(counts, top + 1, n, log, c);
                FseEntry table[64];
                if (fse_build_decoder(c, table)) {
                    FseEncoder e;
                    e.build(table, c.log);
                    const size_t h = fse_write_counts(c, fse_out + 1);
                    uint8_t bits[256];
                    ZstdBitWriter w(bits);
                    // two states taking turns from the end: the last two
                    // weights start them, the rest go in backwards
                    uint32_t s1, s2;
                    unsigned i = n;
                    if (n & 1) {
                        s1 = e.start(weights[--i]);
                        s2 = e.start(weights[--i]);
                        e.encode(s1, weights[--i], w);
                    } else {
                        s2 = e.start(weights[--i]);
                        s1 = e.start(weights[--i]);
                    }
                    while (i) {
                        e.encode(s2, weights[--i], w);
                        w.flush();
                        if (!i) {
                            break;   // n odd and even both end on state 1's symbols
                        }
                        e.encode(s1, weights[--i], w);
                        w.flush();
                    }
                    e.finish(s2, w);
                    e.finish(s1, w);
                    const size_t b = w.close();
                    if (1 + h + b <= 128 && h + b < 128) {
                        fse_out[0] = uint8_t(h + b);
                        sgcl::detail::copy_bytes(fse_out + 1 + h, bits, b);
                        fse = 1 + h + b;
                    }
                }
            }
        }
        // the direct form: up to 128 weights
        const size_t direct = n <= 128 ? 1 + (n + 1) / 2 : SIZE_MAX;
        if (fse && fse <= direct) {
            sgcl::detail::copy_bytes(out, fse_out, fse);
            return fse;
        }
        if (direct == SIZE_MAX) {
            return 0;
        }
        out[0] = uint8_t(127 + n);
        for (unsigned i = 0; i < n; i += 2) {
            out[1 + i / 2] = uint8_t(weights[i] << 4 | (i + 1 < n ? weights[i + 1] : 0));
        }
        return direct;
    }

    size_t huf_encode_stream(const uint8_t* p, size_t n, const uint8_t* lengths, const uint16_t* codes, uint8_t* out) noexcept {
        ZstdBitWriter w(out);
        size_t i = n;
        while (i >= 4) {
            for (int k = 0; k < 4; ++k) {
                const uint8_t s = p[--i];
                w.add(codes[s], lengths[s]);
            }
            w.flush();
        }
        while (i) {
            const uint8_t s = p[--i];
            w.add(codes[s], lengths[s]);
        }
        w.flush();
        return w.close();
    }
}

namespace sgcl::inline v1::compress::detail {
    size_t ZstdBitWriter::close() noexcept {
        add(1, 1);
        flush();
        if (_bits) {
            ++_p;
        }
        return size_t(_p - _start);
    }
}
