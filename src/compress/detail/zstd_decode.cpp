//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/compress/detail/zstd_decode.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/compress/detail/block.h>
#include <sgcl/compress/detail/codec_stream.h>
#include <sgcl/compress/detail/zstd_decode.h>
#include <sgcl/compress/detail/zstd_entropy.h>
#include <sgcl/compress/error.h>
#include <sgcl/compress/limits.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/detail/checked.h>
#include <sgcl/core/detail/lent.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>
#include <sgcl/hash/detail/xxhash.h>

#include <algorithm>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <new>
#include <type_traits>
#include <utility>

namespace sgcl::inline v1::compress::detail {
    void zstd_fill_values(ZstdSeqTable& t, ZstdCode kind) noexcept {
        const unsigned size = 1u << t.log;
        for (unsigned u = 0; u < size; ++u) {
            const FseEntry& f = t.entry[u];
            const unsigned s = f.symbol;
            ZstdSeqEntry& e = t.seq[u];
            e.next = f.next;
            e.bits = f.bits;
            switch (kind) {
                case ZstdCode::literal:
                    e.extra = ZstdLiteralBits[s];
                    e.value = ZstdLiteralBase[s];
                    break;
                case ZstdCode::match:
                    e.extra = ZstdMatchBits[s];
                    e.value = ZstdMatchBase[s];
                    break;
                case ZstdCode::offset:
                    e.extra = uint8_t(s);
                    e.value = uint32_t(1) << s;   // offset values: 2^code plus the code's bits
                    break;
            }
        }
    }

    bool zstd_build_seq(ZstdSeqTable& t, const FseCounts& c, ZstdCode kind) noexcept {
        const unsigned log = c.log;
        const unsigned size = 1u << log;
        const unsigned mask = size - 1;
        unsigned high = size - 1;
        uint8_t spread[512];
        uint16_t next[64];
        const unsigned symbols = c.symbols;
        if (symbols > 64) {
            return false;
        }
        for (unsigned s = 0; s < symbols; ++s) {
            if (c.count[s] == -1) {
                spread[high--] = uint8_t(s);
                next[s] = 1;
            } else {
                next[s] = uint16_t(c.count[s]);
            }
        }
        const unsigned step = (size >> 1) + (size >> 3) + 3;
        unsigned position = 0;
        if (high == size - 1) {
            // no "less than one": every step lands in the table
            for (unsigned s = 0; s < symbols; ++s) {
                for (int i = 0; i < c.count[s]; ++i) {
                    spread[position] = uint8_t(s);
                    position = (position + step) & mask;
                }
            }
        } else {
            for (unsigned s = 0; s < symbols; ++s) {
                for (int i = 0; i < c.count[s]; ++i) {
                    spread[position] = uint8_t(s);
                    do {
                        position = (position + step) & mask;
                    } while (position > high);
                }
            }
        }
        if (position != 0) {
            return false;   // the counts do not fill the table
        }
        const uint32_t* const base = kind == ZstdCode::literal ? ZstdLiteralBase : kind == ZstdCode::match ? ZstdMatchBase : ZstdOffsetTables.base;
        const uint8_t* const extra = kind == ZstdCode::literal ? ZstdLiteralBits : kind == ZstdCode::match ? ZstdMatchBits : ZstdOffsetTables.bits;
        for (unsigned u = 0; u < size; ++u) {
            const unsigned s = spread[u];
            const unsigned x = next[s]++;
            const unsigned bits = log - (31 - unsigned(std::countl_zero(uint32_t(x))));
            t.seq[u] = ZstdSeqEntry {base[s], uint16_t((x << bits) - size), uint8_t(bits), extra[s]};
        }
        return true;
    }

    bool zstd_build_seq_from_counts(ZstdSeqTable& t, const FseCounts& c, ZstdCode kind) noexcept {
        t.log = c.log;
        t.predefined = false;
        t.valid = zstd_build_seq(t, c, kind);
        return t.valid;
    }

    bool zstd_build_from_counts(ZstdSeqTable& t, const FseCounts& c, ZstdCode kind) noexcept {
        t.log = c.log;
        t.predefined = false;
        t.valid = fse_build_decoder(c, t.entry) && zstd_build_seq(t, c, kind);
        return t.valid;
    }

    void zstd_build_default(ZstdSeqTable& t, ZstdCode kind) noexcept {
        FseCounts c;
        const int16_t* d = kind == ZstdCode::literal ? ZstdLiteralDefault : kind == ZstdCode::match ? ZstdMatchDefault : ZstdOffsetDefault;
        const unsigned n = kind == ZstdCode::literal ? 36 : kind == ZstdCode::match ? 53 : 29;
        for (unsigned i = 0; i < n; ++i) {
            c.count[i] = d[i];
        }
        c.symbols = n;
        c.log = kind == ZstdCode::offset ? 5 : 6;
        zstd_build_from_counts(t, c, kind);
    }

    const ZstdDefaults& ZstdDefaults::get() noexcept {
        static const ZstdDefaults d;
        return d;
    }

    bool zstd_huf_decode(const HufTable& t, const uint8_t* p, size_t n, bool four, uint8_t* out, size_t regenerated) noexcept {
        const unsigned max_bits = t.max_bits;
        auto stream = [&](const uint8_t* b, const uint8_t* e, uint8_t* o, size_t count) noexcept -> bool {
            ZstdBitReader r;
            if (!r.open(b, e)) {
                return false;
            }
            uint8_t* const end = o + count;
            // four symbols a refill while there are four to make
            while (end - o >= 4) {
                r.refill();
                for (int k = 0; k < 4; ++k) {
                    const HufEntry en = t.entry[r.peek(int(max_bits))];
                    r.skip(en.bits);
                    *o++ = en.symbol;
                }
            }
            while (o < end) {
                r.refill();
                const HufEntry en = t.entry[r.peek(int(max_bits))];
                r.skip(en.bits);
                *o++ = en.symbol;
            }
            return r.finished();
        };
        if (!four) {
            return stream(p, p + n, out, regenerated);
        }
        if (n < 10) {
            return false;
        }
        const size_t s1 = size_t(p[0]) | size_t(p[1]) << 8;
        const size_t s2 = size_t(p[2]) | size_t(p[3]) << 8;
        const size_t s3 = size_t(p[4]) | size_t(p[5]) << 8;
        if (6 + s1 + s2 + s3 > n) {
            return false;
        }
        const size_t s4 = n - 6 - s1 - s2 - s3;
        const size_t q = (regenerated + 3) / 4;
        if (3 * q > regenerated) {
            return false;
        }
        const uint8_t* b = p + 6;
        // the four streams side by side: four bit readers, one symbol from
        // each in turn, while each has four to make
        ZstdBitReader r[4];
        const uint8_t* starts[5] = {b, b + s1, b + s1 + s2, b + s1 + s2 + s3, b + s1 + s2 + s3 + s4};
        uint8_t* o[4] = {out, out + q, out + 2 * q, out + 3 * q};
        uint8_t* const ends[4] = {out + q, out + 2 * q, out + 3 * q, out + regenerated};
        for (int i = 0; i < 4; ++i) {
            if (!r[i].open(starts[i], starts[i + 1])) {
                return false;
            }
        }
        const size_t last = regenerated - 3 * q;
        size_t common = std::min(q, last);   // the symbols every stream has
        // while every stream has 8 bytes before its word: refills without
        // tests, and 4 symbols of 11 bits at most from each (44 bits, of
        // the 57 a refill leaves)
        while (common >= 4 && r[0].roomy8() && r[1].roomy8() && r[2].roomy8() && r[3].roomy8()) {
            for (int i = 0; i < 4; ++i) {
                r[i].refill_fast();
            }
            for (int k = 0; k < 4; ++k) {
                for (int i = 0; i < 4; ++i) {
                    const HufEntry en = t.entry[r[i].peek_fast(int(max_bits))];
                    r[i].skip(en.bits);
                    *o[i]++ = en.symbol;
                }
            }
            common -= 4;
        }
        while (common >= 4) {
            for (int i = 0; i < 4; ++i) {
                r[i].refill();
            }
            for (int k = 0; k < 4; ++k) {
                for (int i = 0; i < 4; ++i) {
                    const HufEntry en = t.entry[r[i].peek(int(max_bits))];
                    r[i].skip(en.bits);
                    *o[i]++ = en.symbol;
                }
            }
            common -= 4;
        }
        for (int i = 0; i < 4; ++i) {
            while (o[i] < ends[i]) {
                r[i].refill();
                const HufEntry en = t.entry[r[i].peek(int(max_bits))];
                r[i].skip(en.bits);
                *o[i]++ = en.symbol;
            }
            if (!r[i].finished()) {
                return false;
            }
        }
        return true;
    }

    size_t zstd_literals_size(const uint8_t* p, size_t n) noexcept {
        if (n == 0) {
            return 0;
        }
        const unsigned type = p[0] & 3;
        const unsigned format = (p[0] >> 2) & 3;
        size_t size;
        if (type < 2) {
            if ((format & 1) == 0) {
                size = p[0] >> 3;
            } else if (format == 1) {
                size = n < 2 ? 0 : (p[0] >> 4) | size_t(p[1]) << 4;
            } else {
                size = n < 3 ? 0 : (p[0] >> 4) | size_t(p[1]) << 4 | size_t(p[2]) << 12;
            }
        } else if (format < 2) {
            size = n < 3 ? 0 : ((uint32_t(p[0]) | uint32_t(p[1]) << 8 | uint32_t(p[2]) << 16) >> 4) & 0x3FF;
        } else if (format == 2) {
            size = n < 4 ? 0 : (zstd_le32(p) >> 4) & 0x3FFF;
        } else {
            size = n < 5 ? 0 : size_t(((uint64_t(zstd_le32(p)) | uint64_t(p[4]) << 32) >> 4) & 0x3FFFF);
        }
        return std::min(size, ZstdBlockMax);
    }

    size_t zstd_literals(const uint8_t* p, size_t n, ZstdEntropy& e, uint8_t* lit, size_t& count, ZstdBlockResult& r) noexcept {
        if (n == 0) {
            r = {ZstdFail::truncated, 0, 0, "zstd: a block with no literals section"};
            return 0;
        }
        const unsigned type = p[0] & 3;
        const unsigned format = (p[0] >> 2) & 3;
        if (type < 2) {
            // raw or one byte repeated: a header of 1, 2 or 3 bytes
            size_t head, size;
            if ((format & 1) == 0) {
                head = 1;
                size = p[0] >> 3;
            } else if (format == 1) {
                if (n < 2) {
                    r = {ZstdFail::truncated, 0, n, "zstd: a literals header cut short"};
                    return 0;
                }
                head = 2;
                size = (p[0] >> 4) | size_t(p[1]) << 4;
            } else {
                if (n < 3) {
                    r = {ZstdFail::truncated, 0, n, "zstd: a literals header cut short"};
                    return 0;
                }
                head = 3;
                size = (p[0] >> 4) | size_t(p[1]) << 4 | size_t(p[2]) << 12;
            }
            if (size > ZstdBlockMax) {
                r = {ZstdFail::corrupt, 0, 0, "zstd: more literals than a block holds"};
                return 0;
            }
            if (type == 0) {
                if (n - head < size) {
                    r = {ZstdFail::truncated, 0, n, "zstd: raw literals cut short"};
                    return 0;
                }
                sgcl::detail::copy_bytes(lit, p + head, size);
                count = size;
                return head + size;
            }
            if (n - head < 1) {
                r = {ZstdFail::truncated, 0, n, "zstd: repeated literals cut short"};
                return 0;
            }
            sgcl::detail::fill_bytes(lit, p[head], size);
            count = size;
            return head + 1;
        }
        // compressed or treeless: 3, 4 or 5 bytes of header
        size_t head, regenerated, compressed;
        bool four = format != 0;
        if (format < 2) {
            if (n < 3) {
                r = {ZstdFail::truncated, 0, n, "zstd: a literals header cut short"};
                return 0;
            }
            head = 3;
            const uint32_t v = uint32_t(p[0]) | uint32_t(p[1]) << 8 | uint32_t(p[2]) << 16;
            regenerated = (v >> 4) & 0x3FF;
            compressed = (v >> 14) & 0x3FF;
        } else if (format == 2) {
            if (n < 4) {
                r = {ZstdFail::truncated, 0, n, "zstd: a literals header cut short"};
                return 0;
            }
            head = 4;
            const uint32_t v = zstd_le32(p);
            regenerated = (v >> 4) & 0x3FFF;
            compressed = (v >> 18) & 0x3FFF;
        } else {
            if (n < 5) {
                r = {ZstdFail::truncated, 0, n, "zstd: a literals header cut short"};
                return 0;
            }
            head = 5;
            const uint64_t v = uint64_t(zstd_le32(p)) | uint64_t(p[4]) << 32;
            regenerated = size_t((v >> 4) & 0x3FFFF);
            compressed = size_t((v >> 22) & 0x3FFFF);
        }
        if (regenerated > ZstdBlockMax) {
            r = {ZstdFail::corrupt, 0, 0, "zstd: more literals than a block holds"};
            return 0;
        }
        if (n - head < compressed) {
            r = {ZstdFail::truncated, 0, n, "zstd: compressed literals cut short"};
            return 0;
        }
        const uint8_t* q = p + head;
        size_t streams = compressed;
        if (type == 2) {
            const size_t t = huf_read_table(q, compressed, e.huf);
            if (!t) {
                e.huf.valid = false;
                r = {ZstdFail::corrupt, 0, head, "zstd: a Huffman table that is not valid"};
                return 0;
            }
            q += t;
            streams -= t;
        } else if (!e.huf.valid) {
            r = {ZstdFail::corrupt, 0, 0, "zstd: treeless literals with no table before"};
            return 0;
        }
        if (!zstd_huf_decode(e.huf, q, streams, four, lit, regenerated)) {
            r = {ZstdFail::corrupt, 0, head, "zstd: Huffman-coded literals that do not decode"};
            return 0;
        }
        count = regenerated;
        return head + compressed;
    }

    size_t zstd_seq_table(unsigned mode, const uint8_t* p, size_t n, ZstdSeqTable& t, ZstdCode kind, const ZstdSeqTable& predefined) noexcept {
        switch (mode) {
            case 0:
                (void)predefined;
                t.valid = true;
                t.predefined = true;
                return 0;
            case 1: {
                t.predefined = false;
                if (n < 1 || p[0] > zstd_max_symbol(kind)) {
                    return SIZE_MAX;
                }
                t.log = 0;
                fse_build_rle(t.entry, p[0]);
                zstd_fill_values(t, kind);
                t.valid = true;
                return 1;
            }
            case 2: {
                t.predefined = false;
                FseCounts c;
                const size_t used = fse_read_counts(p, n, c, zstd_max_symbol(kind) + 1, zstd_max_log(kind));
                if (!used || !zstd_build_seq_from_counts(t, c, kind)) {
                    t.valid = false;
                    return SIZE_MAX;
                }
                return used;
            }
            default:
                return t.valid ? 0 : SIZE_MAX;   // the table before
        }
    }

    ZstdBlockResult zstd_decode_block(const uint8_t* src, size_t n, uint8_t* dst, uint8_t* dst_end, const uint8_t* low, ZstdEntropy& e,
                                             uint8_t* lit) noexcept {
        ZstdBlockResult r;
        size_t lit_count = 0;
        const size_t lit_size = zstd_literals(src, n, e, lit, lit_count, r);
        if (!lit_size) {
            return r;
        }
        const uint8_t* p = src + lit_size;
        const uint8_t* const end = src + n;
        auto fail = [&](ZstdFail why, const uint8_t* at, const char* text) noexcept {
            return ZstdBlockResult {why, 0, size_t(at - src), text};
        };
        if (p >= end) {
            return fail(ZstdFail::truncated, p, "zstd: a block with no sequences section");
        }
        // the number of sequences
        size_t count = *p++;
        if (count >= 128) {
            if (count < 255) {
                if (p >= end) {
                    return fail(ZstdFail::truncated, p, "zstd: a sequences header cut short");
                }
                count = ((count - 128) << 8) + *p++;
            } else {
                if (end - p < 2) {
                    return fail(ZstdFail::truncated, p, "zstd: a sequences header cut short");
                }
                count = size_t(p[0]) + (size_t(p[1]) << 8) + 0x7F00;
                p += 2;
            }
        }
        uint8_t* op = dst;
        const uint8_t* lp = lit;
        const uint8_t* const lend = lit + lit_count;
        if (count == 0) {
            if (p != end) {
                return fail(ZstdFail::corrupt, p, "zstd: bytes after a block with no sequences");
            }
            if (lit_count > size_t(dst_end - dst)) {
                return fail(ZstdFail::overflow, src, "zstd: a block makes more than its room");
            }
            sgcl::detail::copy_bytes(op, lit, lit_count);
            return {ZstdFail::none, lit_count, 0, nullptr};
        }
        if (p >= end) {
            return fail(ZstdFail::truncated, p, "zstd: a sequences header cut short");
        }
        const unsigned modes = *p++;
        if (modes & 3) {
            return fail(ZstdFail::corrupt, p - 1, "zstd: reserved bits of the sequences' modes set");
        }
        const ZstdDefaults& defaults = ZstdDefaults::get();
        size_t used = zstd_seq_table(modes >> 6, p, size_t(end - p), e.literal, ZstdCode::literal, defaults.literal);
        if (used == SIZE_MAX) {
            return fail(ZstdFail::corrupt, p, "zstd: a literal lengths table that is not valid");
        }
        p += used;
        used = zstd_seq_table((modes >> 4) & 3, p, size_t(end - p), e.offset, ZstdCode::offset, defaults.offset);
        if (used == SIZE_MAX) {
            return fail(ZstdFail::corrupt, p, "zstd: an offsets table that is not valid");
        }
        p += used;
        used = zstd_seq_table((modes >> 2) & 3, p, size_t(end - p), e.match, ZstdCode::match, defaults.match);
        if (used == SIZE_MAX) {
            return fail(ZstdFail::corrupt, p, "zstd: a match lengths table that is not valid");
        }
        p += used;
        ZstdSeqDecoder d;
        if (!d.bits.open(p, end)) {
            return fail(ZstdFail::corrupt, p, "zstd: a sequences bitstream with no end mark");
        }
        const ZstdSeqTable& lt = e.literal.predefined ? defaults.literal : e.literal;
        const ZstdSeqTable& ot = e.offset.predefined ? defaults.offset : e.offset;
        const ZstdSeqTable& mt = e.match.predefined ? defaults.match : e.match;
        d.ll_t = lt.seq;
        d.of_t = ot.seq;
        d.ml_t = mt.seq;
        d.ll_s = unsigned(d.bits.read(int(lt.log)));
        d.of_s = unsigned(d.bits.read(int(ot.log)));
        d.ml_s = unsigned(d.bits.read(int(mt.log)));
        d.rep0 = e.rep[0];
        d.rep1 = e.rep[1];
        d.rep2 = e.rep[2];
        // which check refused a sequence (from values: nothing of the loop's
        // taken by reference)
        const size_t at = size_t(p - src);
        auto refused = [at](const ZstdSeq& s, size_t literals, size_t room) noexcept {
            if (s.ll > literals) {
                return ZstdBlockResult {ZstdFail::corrupt, 0, at, "zstd: a sequence takes more literals than there are"};
            }
            if (s.ll + s.ml > room) {
                return ZstdBlockResult {ZstdFail::overflow, 0, at, "zstd: a block makes more than its room"};
            }
            if (s.offset == SIZE_MAX) {
                return ZstdBlockResult {ZstdFail::corrupt, 0, at, "zstd: a repeated offset of 0"};
            }
            return ZstdBlockResult {ZstdFail::offset, 0, at, "zstd: a match before the data"};
        };
        // every sequence but the last, first while the stream has the room
        // for refills without tests, then with them; the last with no states
        const size_t body = count - 1;
        size_t k = 0;
        while (k < body && d.bits.roomy()) {
            const ZstdSeq s = d.next<true, false>();
            if (!zstd_execute(s, op, lp, lend, dst_end, low)) [[unlikely]] {
                return refused(s, size_t(lend - lp), size_t(dst_end - op));
            }
            ++k;
        }
        for (; k < body; ++k) {
            const ZstdSeq s = d.next<false, false>();
            if (!zstd_execute(s, op, lp, lend, dst_end, low)) [[unlikely]] {
                return refused(s, size_t(lend - lp), size_t(dst_end - op));
            }
        }
        const ZstdSeq s = d.next<false, true>();
        if (!zstd_execute(s, op, lp, lend, dst_end, low)) [[unlikely]] {
            return refused(s, size_t(lend - lp), size_t(dst_end - op));
        }
        if (d.bits.overflowed() || !d.bits.finished()) {
            return fail(ZstdFail::corrupt, p, "zstd: a sequences bitstream that does not end where it should");
        }
        // the literals after the last sequence
        const size_t tail = size_t(lend - lp);
        if (tail > size_t(dst_end - op)) {
            return fail(ZstdFail::overflow, p, "zstd: a block makes more than its room");
        }
        sgcl::detail::copy_bytes(op, lp, tail);
        op += tail;
        e.rep[0] = uint32_t(d.rep0);
        e.rep[1] = uint32_t(d.rep1);
        e.rep[2] = uint32_t(d.rep2);
        return {ZstdFail::none, size_t(op - dst), 0, nullptr};
    }

    const char* ZstdFrameHeader::read(const uint8_t* p, size_t n, bool& more) noexcept {
        more = false;
        size = 0;
        if (n < 5) {
            more = true;
            return nullptr;
        }
        const uint8_t fhd = p[4];
        const unsigned fcs_flag = fhd >> 6;
        single_segment = fhd & 0x20;
        if (fhd & 0x08) {
            return "zstd: a reserved bit of the frame header set";
        }
        checksum = fhd & 0x04;
        const unsigned did_flag = fhd & 3;
        const size_t did_size = did_flag == 0 ? 0 : did_flag == 1 ? 1 : did_flag == 2 ? 2 : 4;
        const size_t fcs_size = fcs_flag == 0 ? (single_segment ? 1 : 0) : fcs_flag == 1 ? 2 : fcs_flag == 2 ? 4 : 8;
        const size_t need = 5 + (single_segment ? 0 : 1) + did_size + fcs_size;
        if (n < need) {
            more = true;
            return nullptr;
        }
        size_t at = 5;
        window = 0;
        if (!single_segment) {
            const unsigned wd = p[at++];
            const unsigned exponent = wd >> 3;
            const unsigned mantissa = wd & 7;
            const uint64_t base = uint64_t(1) << (10 + exponent);
            window = base + (base / 8) * mantissa;
        }
        dictionary_id = 0;
        for (size_t i = 0; i < did_size; ++i) {
            dictionary_id |= uint32_t(p[at++]) << (8 * i);
        }
        content_size = 0;
        for (size_t i = 0; i < fcs_size; ++i) {
            content_size |= uint64_t(p[at++]) << (8 * i);
        }
        if (fcs_size == 2) {
            content_size += 256;
        }
        has_size = fcs_size != 0;
        if (single_segment) {
            window = content_size;
        }
        size = need;
        return nullptr;
    }

    const char* ZstdDictionaryData::parse(const uint8_t* p, size_t n) noexcept {
        entropy.reset();
        has_entropy = false;
        id = 0;
        bytes.assign(p, p + n);
        content_at = 0;
        if (n < 8 || zstd_le32(p) != ZstdDictionaryMagic) {
            return nullptr;   // raw content
        }
        id = zstd_le32(p + 4);
        size_t at = 8;
        const size_t h = huf_read_table(p + at, n - at, entropy.huf);
        if (!h) {
            return "zstd: a dictionary's Huffman table that is not valid";
        }
        at += h;
        const ZstdDefaults& d = ZstdDefaults::get();
        (void)d;
        size_t u = fse_read_counts(p + at, n - at, of_counts, 32, 8);
        if (!u || !zstd_build_from_counts(entropy.offset, of_counts, ZstdCode::offset)) {
            return "zstd: a dictionary's offsets table that is not valid";
        }
        at += u;
        u = fse_read_counts(p + at, n - at, ml_counts, 53, 9);
        if (!u || !zstd_build_from_counts(entropy.match, ml_counts, ZstdCode::match)) {
            return "zstd: a dictionary's match lengths table that is not valid";
        }
        at += u;
        u = fse_read_counts(p + at, n - at, ll_counts, 36, 9);
        if (!u || !zstd_build_from_counts(entropy.literal, ll_counts, ZstdCode::literal)) {
            return "zstd: a dictionary's literal lengths table that is not valid";
        }
        at += u;
        if (n - at < 12) {
            return "zstd: a dictionary cut short in its offsets";
        }
        for (int i = 0; i < 3; ++i) {
            entropy.rep[i] = zstd_le32(p + at + 4 * i);
        }
        at += 12;
        content_at = at;
        for (int i = 0; i < 3; ++i) {
            if (entropy.rep[i] == 0 || entropy.rep[i] > content_size()) {
                return "zstd: a dictionary's offset past its content";
            }
        }
        has_entropy = true;
        return nullptr;
    }

    namespace {
        // The work of a decompress in memory (ZstdWork, 153 676 B: a
        // block's literals and the tables), lent by the thread
        // (core/detail/lent.h) and not made by every call: a 160 KiB block
        // from malloc a call was 328 771 B allocated for a column of two
        // buffers of tens of bytes of an Arrow file (package 1313, the peer
        // stores' K2). The call is synchronous and noexcept, never
        // suspends, hands nothing to another thread and keeps nothing past
        // its return; a call made while every slot is out (a stack trace's
        // section decompressed inside a decompress) gets one of its own.
        // A kind of its own, so that its slots hold this size alone: the
        // block is kept after the call (it is under LentKeep) while the
        // thread keeps less than LentThreadKeep in all, and let go
        // otherwise
        struct ZstdLentWork {
            sgcl::detail::ScratchVector<uint8_t> bytes;
        };

        template<class F>
        void lent_each(ZstdLentWork& w, F& f) noexcept {
            f(w.bytes);
        }

        static_assert(alignof(ZstdWork) <= alignof(std::max_align_t), "the scratch's bytes come from realloc");
        static_assert(std::is_trivially_destructible_v<ZstdWork>, "the work is left in the scratch with no destructor run");
        static_assert(sizeof(ZstdWork) <= sgcl::detail::LentKeep, "the slot is kept between calls");
    }

    expected<vector<byte>, error> zstd_decompress_all(const uint8_t* p, size_t n, const limits& l) noexcept {
        auto fail = [](errc code, uint64_t at, const char* text) noexcept {
            return unexpected<error>(error(code, at, string(text)));
        };
        const uint64_t ceiling = l.max_size == UINT64_MAX ? UINT64_MAX : l.max_size + 1;
        vector<byte> result;
        size_t capacity = 0;
        size_t total = 0;
        auto out = [&]() noexcept {
            return reinterpret_cast<uint8_t*>(result.data());
        };
        // the least room a growth makes: 64 KiB while a frame's size is not
        // known (blocks of unknown output come), none for a frame whose
        // header's size is believed whole: its room is that size exactly
        // (package 1313: a frame of 64 bytes passed no limits set aside
        // 64 KiB, a thousand times what it held, for every call)
        uint64_t least = uint64_t(1) << 16;
        auto grow = [&](uint64_t end) noexcept {
            const uint64_t target = std::min(end, ceiling);
            if (target <= capacity) {
                return;
            }
            const uint64_t c = std::min<uint64_t>(std::max<uint64_t>({target, uint64_t(capacity) * 2, least}), ceiling);
            vector<byte> grown;
            sgcl::detail::VectorOverwrite::resize(grown, size_t(c) + ZstdOutSlack);   // every byte written before it is returned: resize(total) below
            sgcl::detail::copy_bytes(grown.data(), result.data(), total);
            result = std::move(grown);
            capacity = size_t(c);
        };
        sgcl::detail::Lent<ZstdLentWork> lent;
        ZstdWork* work = nullptr;   // its tables made at the first frame's header, not before bytes said this is a stream
        size_t at = 0;
        bool any = false;
        while (at < n || !any) {
            if (n - at < 4) {
                return fail(errc::unexpected_end, n, any ? "zstd: data after the last frame is not a frame" : "zstd: unexpected end before a frame");
            }
            any = true;
            const uint32_t magic = zstd_le32(p + at);
            if ((magic & 0xFFFFFFF0u) == ZstdSkippableMagic) {
                if (n - at < 8) {
                    return fail(errc::unexpected_end, n, "zstd: unexpected end in a skippable frame");
                }
                const uint64_t size = zstd_le32(p + at + 4);
                if (size > n - at - 8) {
                    return fail(errc::unexpected_end, n, "zstd: unexpected end in a skippable frame");
                }
                at += 8 + size_t(size);
                continue;
            }
            if (magic != ZstdMagic) {
                return fail(errc::invalid_header, at, at ? "zstd: data after the last frame is not a frame" : "zstd: not a zstd frame");
            }
            ZstdFrameHeader h;
            bool more = false;
            if (const char* wrong = h.read(p + at, n - at, more)) {
                return fail(errc::invalid_header, at, wrong);
            }
            if (more) {
                return fail(errc::unexpected_end, n, "zstd: unexpected end in a frame header");
            }
            if (h.dictionary_id) {
                return fail(errc::dictionary_required, at, "zstd: the frame was made with a dictionary");
            }
            // no window is made here: the blocks are decoded straight into
            // the result, whose bytes are the history, so the window is not
            // held against max_memory (max_size bounds what is made), as
            // libzstd's one-shot decoding takes such frames (quality-1 Q9;
            // RFC 8878 3.1.1.1.2 lets a decoder refuse a window it cannot
            // hold, and a stream, which holds one, still does). A window
            // descriptor past 2^31 (its log past 31) is refused as libzstd
            // refuses it in every form (ZSTD_WINDOWLOG_MAX): no encoder
            // makes one
            if (!h.single_segment && h.window >= (uint64_t(1) << 32)) {
                return fail(errc::too_large, at, "zstd: a window past 2^31 bytes and its mantissa, more than any decoder holds");
            }
            if (h.has_size) {
                if (h.content_size > l.max_size || total + h.content_size > l.max_size) {
                    return fail(errc::too_large, at, "zstd: decompressed data past the limit");
                }
                // the size the header gives is a hint only as far as the
                // input's bytes from the frame on (n - at: the frame's and
                // those after it) make it at ZstdContentRatio; past that the
                // room doubles as blocks come (an RLE block makes 128 KB of
                // 4 bytes: a frame of a dozen bytes saying 1 GiB set aside
                // the gigabyte), max_size still the bound
                const sgcl::detail::IngressReserve reserve{.declared = h.content_size, .arrived = n - at, .ratio = ZstdContentRatio};
                least = reserve.initial() < h.content_size ? uint64_t(1) << 16 : 0;   // believed whole: no more than it
                grow(total + reserve.initial());
            } else {
                least = uint64_t(1) << 16;
            }
            const size_t block_max = size_t(std::min<uint64_t>(h.window, ZstdBlockMax));
            at += h.size;
            const size_t frame_start = total;
            if (!work) {
                lent->bytes.reserve(sizeof(ZstdWork));   // the call after the thread's first allocates nothing
                work = ::new (static_cast<void*>(lent->bytes.data())) ZstdWork;
            }
            work->entropy.reset();
            for (;;) {
                if (n - at < 3) {
                    return fail(errc::unexpected_end, n, "zstd: unexpected end at a block's header");
                }
                const uint32_t bh = uint32_t(p[at]) | uint32_t(p[at + 1]) << 8 | uint32_t(p[at + 2]) << 16;
                const bool last = bh & 1;
                const unsigned type = (bh >> 1) & 3;
                const size_t size = bh >> 3;
                at += 3;
                if (type == 3) {
                    return fail(errc::corrupt, at - 3, "zstd: a block of the reserved type");
                }
                if (size > block_max) {
                    return fail(errc::corrupt, at - 3, "zstd: a block larger than the frame allows");
                }
                if (type == 0) {
                    if (size > n - at) {
                        return fail(errc::unexpected_end, n, "zstd: unexpected end in a block");
                    }
                    grow(uint64_t(total) + size);
                    if (uint64_t(total) + size > l.max_size) {
                        return fail(errc::too_large, at, "zstd: decompressed data past the limit");
                    }
                    sgcl::detail::copy_bytes(out() + total, p + at, size);
                    total += size;
                    at += size;
                } else if (type == 1) {
                    if (n - at < 1) {
                        return fail(errc::unexpected_end, n, "zstd: unexpected end in a block");
                    }
                    grow(uint64_t(total) + size);
                    if (uint64_t(total) + size > l.max_size) {
                        return fail(errc::too_large, at, "zstd: decompressed data past the limit");
                    }
                    sgcl::detail::fill_bytes(out() + total, p[at], size);
                    total += size;
                    at += 1;
                } else {
                    if (size > n - at) {
                        return fail(errc::unexpected_end, n, "zstd: unexpected end in a block");
                    }
                    // the room: a block's most, no further than the size the
                    // header gives (no growth past it at the frame's end)
                    uint64_t room_end = uint64_t(total) + block_max;
                    const bool sized = h.has_size && frame_start + h.content_size < room_end;
                    if (sized) {
                        room_end = frame_start + h.content_size;
                    }
                    grow(room_end);
                    const bool limited = capacity < room_end;
                    uint8_t* dst = out() + total;
                    // a match reaches the frame's start while the frame is
                    // shorter than its window, and the window before the
                    // block after that: what the stream keeps, so that both
                    // forms take and refuse the same frames (audit compress-b 10)
                    const size_t low_at = total - frame_start < h.window ? frame_start : size_t(total - h.window);
                    auto r = zstd_decode_block(p + at, size, dst, out() + (limited ? capacity : size_t(room_end)), out() + low_at, work->entropy,
                                               work->literals);
                    if (r.status != ZstdFail::none) {
                        if (r.status == ZstdFail::overflow && limited) {
                            return fail(errc::too_large, at, "zstd: decompressed data past the limit");
                        }
                        if (r.status == ZstdFail::overflow && sized) {
                            return fail(errc::corrupt, at, "zstd: the content differs in size from the frame's header");
                        }
                        if (r.status == ZstdFail::offset && low_at > frame_start) {
                            return fail(errc::corrupt, at + r.at, ZstdPastWindow);
                        }
                        return fail(r.status == ZstdFail::truncated ? errc::corrupt : errc::corrupt, at + r.at, r.text);
                    }
                    total += r.written;
                    if (total > l.max_size) {
                        return fail(errc::too_large, at, "zstd: decompressed data past the limit");
                    }
                    at += size;
                }
                if (last) {
                    break;
                }
            }
            if (h.checksum) {
                if (n - at < 4) {
                    return fail(errc::unexpected_end, n, "zstd: unexpected end at the content checksum");
                }
                if (uint32_t(hash::detail::xxh64(out() + frame_start, total - frame_start, 0)) != zstd_le32(p + at)) {
                    return fail(errc::checksum, at, "zstd: the content checksum does not match");
                }
                at += 4;
            }
            if (h.has_size && total - frame_start != h.content_size) {
                return fail(errc::corrupt, at, "zstd: the content differs in size from the frame's header");
            }
        }
        result.resize(total);
        give_back_room(result, n);   // a room past twice the result and 8 times the input given back (DESIGN 1016)
        return result;
    }

    auto ZstdFrameDecoder::decode(const uint8_t*& in, const uint8_t* end, bool final, uint8_t* out, size_t& pos, size_t cap) noexcept -> CodecStatus {
        for (;;) {
            if (_out_begin < _out_end) {
                const size_t k = std::min(_out_end - _out_begin, cap - pos);
                sgcl::detail::copy_bytes(out + pos, _buffer.get() + _out_begin, k);
                pos += k;
                _out_begin += k;
                if (_out_begin < _out_end) {
                    return CodecStatus::need_room;
                }
            }
            switch (_stage) {
                case Stage::magic: {
                    if (!_gather(in, end, 4)) {
                        if (final) {
                            if (_have == 0 && _frames > 0) {
                                return CodecStatus::done;
                            }
                            return _fail(errc::unexpected_end, "zstd: unexpected end before a frame");
                        }
                        return CodecStatus::need_input;
                    }
                    const uint32_t magic = zstd_le32(_head);
                    if ((magic & 0xFFFFFFF0u) == ZstdSkippableMagic) {
                        _have = 0;
                        _stage = Stage::skip_size;
                    } else if (magic == ZstdMagic) {
                        _stage = Stage::header;   // the header is gathered after the magic, in _head
                    } else {
                        return _fail(errc::invalid_header, _frames ? "zstd: data after the last frame is not a frame" : "zstd: not a zstd frame");
                    }
                    break;
                }
                case Stage::skip_size: {
                    if (!_gather(in, end, 4)) {
                        return _more(final, "zstd: unexpected end in a skippable frame");
                    }
                    _skip = zstd_le32(_head);
                    _have = 0;
                    _stage = Stage::skip;
                    break;
                }
                case Stage::skip: {
                    const size_t k = size_t(std::min<uint64_t>(_skip, uint64_t(end - in)));
                    in += k;
                    _taken += k;
                    _skip -= k;
                    if (_skip) {
                        return _more(final, "zstd: unexpected end in a skippable frame");
                    }
                    ++_frames;
                    _stage = Stage::magic;
                    break;
                }
                case Stage::header: {
                    if (!_gather(in, end, 5)) {
                        return _more(final, "zstd: unexpected end in a frame header");
                    }
                    bool more = false;
                    const char* wrong = _h.read(_head, _have, more);
                    if (wrong) {
                        return _fail(errc::invalid_header, wrong);
                    }
                    if (more) {
                        const uint8_t fhd = _head[4];
                        const unsigned did = fhd & 3;
                        const unsigned fcs = fhd >> 6;
                        const size_t need = 5 + ((fhd & 0x20) ? 0 : 1) + (did == 0 ? 0 : did == 1 ? 1 : did == 2 ? 2 : 4) +
                                            (fcs == 0 ? ((fhd & 0x20) ? 1 : 0) : fcs == 1 ? 2 : fcs == 2 ? 4 : 8);
                        if (!_gather(in, end, need)) {
                            return _more(final, "zstd: unexpected end in a frame header");
                        }
                        wrong = _h.read(_head, _have, more);
                        if (wrong) {
                            return _fail(errc::invalid_header, wrong);
                        }
                    }
                    _have = 0;
                    if (auto e = _start_frame()) {
                        return *e;
                    }
                    _stage = Stage::block_header;
                    break;
                }
                case Stage::block_header: {
                    if (!_gather(in, end, 3)) {
                        return _more(final, "zstd: unexpected end at a block's header");
                    }
                    const uint32_t bh = uint32_t(_head[0]) | uint32_t(_head[1]) << 8 | uint32_t(_head[2]) << 16;
                    _have = 0;
                    _last = bh & 1;
                    _type = (bh >> 1) & 3;
                    _size = bh >> 3;
                    if (_type == 3) {
                        return _fail(errc::corrupt, "zstd: a block of the reserved type");
                    }
                    if (_size > _block_max) {
                        return _fail(errc::corrupt, "zstd: a block larger than the frame allows");
                    }
                    _block_have = 0;
                    _block_at = _taken;
                    _stage = Stage::block_data;
                    break;
                }
                case Stage::block_data: {
                    const size_t want = _type == 1 ? 1 : _size;
                    const uint8_t* data;
                    if (_block_have == 0 && size_t(end - in) >= want) {
                        data = in;
                        in += want;
                        _taken += want;
                    } else {
                        if (_block_have == 0 && _block_capacity < want) {
                            // a block split over the input gathered here, as
                            // large as the largest such block so far
                            _block.reset(new uint8_t[want]);
                            _block_capacity = want;
                        }
                        const size_t k = std::min(want - _block_have, size_t(end - in));
                        sgcl::detail::copy_bytes(_block.get() + _block_have, in, k);
                        in += k;
                        _taken += k;
                        _block_have += k;
                        if (_block_have < want) {
                            return _more(final, "zstd: unexpected end in a block");
                        }
                        data = _block.get();
                    }
                    if (auto e = _decode_block(data)) {
                        return *e;
                    }
                    _stage = _last ? (_h.checksum ? Stage::checksum : Stage::frame_end) : Stage::block_header;
                    break;
                }
                case Stage::checksum: {
                    if (!_gather(in, end, 4)) {
                        return _more(final, "zstd: unexpected end at the content checksum");
                    }
                    _have = 0;
                    if (uint32_t(_hasher.value()) != zstd_le32(_head)) {
                        return _fail(errc::checksum, "zstd: the content checksum does not match");
                    }
                    _stage = Stage::frame_end;
                    break;
                }
                case Stage::frame_end: {
                    if (_h.has_size && _produced != _h.content_size) {
                        return _fail(errc::corrupt, "zstd: the content differs in size from the frame's header");
                    }
                    ++_frames;
                    _stage = Stage::magic;
                    break;
                }
            }
        }
    }

    auto ZstdFrameDecoder::_start_frame() noexcept -> optional<CodecStatus> {
        const ZstdDictionaryData* d = _dictionary.get();
        if (_h.dictionary_id) {
            if (!d) {
                return _fail(errc::dictionary_required, "zstd: the frame was made with a dictionary");
            }
            if (d->id && d->id != _h.dictionary_id) {
                return _fail(errc::dictionary_required, "zstd: the frame was made with another dictionary");
            }
        }
        // the whole buffer the frame takes against the limit: the
        // dictionary, twice the window and a block (audit compress-b 7)
        const size_t dict = d ? d->content_size() : 0;
        if (zstd_window_past(_h.window, dict, _max_memory)) {
            return _fail(errc::too_large, "zstd: the frame's window needs more memory than the limit allows");
        }
        _window = size_t(_h.window);
        _block_max = std::min(_window, ZstdBlockMax);
        // the buffer grows with the output, doubling up to its full
        // size: the header's window is believed only as far as the data
        // reaches (DESIGN 548 a)
        _full = dict + 2 * _window + _block_max + ZstdOutSlack;
        // room for the first 16 KiB of a block, grown with what the frame
        // makes (_decode_block), and for a frame that names its content
        // size no more than that content: 444 bytes of a zip entry took
        // two blocks of room, 262 KB
        const size_t reach = std::min(_h.has_size ? size_t(std::min<uint64_t>(_block_max, _h.content_size)) : _block_max, ZstdFirstRoom);
        const size_t first = std::min(_full, dict + reach + ZstdOutSlack);
        if (_capacity < first) {
            _buffer.reset(new uint8_t[first]);
            _capacity = first;
        }
        if (dict) {
            sgcl::detail::copy_bytes(_buffer.get(), d->content_data(), dict);
        }
        _low = 0;
        _pos = dict;
        _produced = 0;
        _hasher.reset();
        if (d && d->has_entropy) {
            *_entropy = d->entropy;
        } else {
            _entropy->reset();
        }
        return nullopt;
    }

    // Room for n bytes at _pos: the buffer grown while it is short of its
    // full size (doubling at least), else the history slid to the front
    void ZstdFrameDecoder::_room_for(size_t n) noexcept {
        if (_pos + n + ZstdOutSlack > _capacity && _capacity < _full) {
            const size_t cap = std::min(_full, std::max(_capacity * 2, _pos + n + ZstdOutSlack));
            std::unique_ptr<uint8_t[]> b(new uint8_t[cap]);
            sgcl::detail::copy_bytes(b.get(), _buffer.get(), _pos);
            _buffer = std::move(b);
            _capacity = cap;
        }
        if (_pos + n + ZstdOutSlack > _capacity) {
            // past twice the window: what a match may still reach is the last window
            const size_t keep = std::min(_pos - _low, _window);
            sgcl::detail::move_bytes(_buffer.get(), _buffer.get() + _pos - keep, keep);
            _pos = keep;
            _low = 0;
        }
    }

    auto ZstdFrameDecoder::_decode_block(const uint8_t* data) noexcept -> optional<CodecStatus> {
        // what the block may make: its frame's content left when the
        // header names it (more is refused), else a whole block
        const size_t room = _h.has_size ? size_t(std::min<uint64_t>(_block_max, _h.content_size - _produced)) : _block_max;
        if (_type != 2 && _size > room) {
            return _fail(errc::corrupt, "zstd: the content is longer than the frame's header says");
        }
        // a raw or RLE block's size is known; a compressed block is decoded
        // into the room the buffer has while it grows, and again into more
        // when it makes more than that (its tables are read again, the
        // same; its repeated offsets are kept only by a decode that ends):
        // the buffer follows what the frame made, not the block's bound.
        // Grown to its full size, the room for a whole block is made first
        // (a slide then, never a decode again)
        const size_t has = _capacity > _pos + ZstdOutSlack ? _capacity - _pos - ZstdOutSlack : 0;
        _room_for(_type != 2 ? _size : _capacity < _full ? std::min(room, has) : room);
        uint8_t* dst = _buffer.get() + _pos;
        size_t made;
        if (_type == 0) {
            sgcl::detail::copy_bytes(dst, data, _size);
            made = _size;
        } else if (_type == 1) {
            sgcl::detail::fill_bytes(dst, data[0], _size);
            made = _size;
        } else {
            // the literals' buffer as large as the block's section names,
            // doubling, not a whole block's from the first
            if (const size_t lits = zstd_literals_size(data, _size); lits + ZstdOutSlack > _literals_capacity) {
                const size_t had = _literals_capacity ? _literals_capacity - ZstdOutSlack : 0;
                _literals_capacity = std::max(lits, std::min(2 * had, ZstdBlockMax)) + ZstdOutSlack;
                _literals.reset(new uint8_t[_literals_capacity]);
            }
            for (;;) {
                // a match reaches the dictionary and the frame's start while
                // the frame is shorter than its window, and the window before
                // the block after that, as in memory (audit compress-b 10)
                const size_t low = _produced < _window ? _low : std::max(_low, _pos - _window);
                const size_t limit = std::min(room, _capacity - ZstdOutSlack - _pos);
                dst = _buffer.get() + _pos;
                auto r = zstd_decode_block(data, _size, dst, dst + limit, _buffer.get() + low, *_entropy, _literals.get());
                if (r.status == ZstdFail::overflow && limit < room) {
                    _room_for(room);
                    continue;
                }
                if (r.status != ZstdFail::none) {
                    _taken = _block_at + r.at;
                    if (r.status == ZstdFail::overflow && room < _block_max) {
                        return _fail(errc::corrupt, "zstd: the content is longer than the frame's header says");
                    }
                    return _fail(errc::corrupt, r.status == ZstdFail::offset && low > _low ? ZstdPastWindow : r.text);
                }
                made = r.written;
                break;
            }
        }
        if (_h.checksum) {
            _hasher.update(span<const byte>(reinterpret_cast<const byte*>(dst), made));
        }
        _produced += made;
        if (_h.has_size && _produced > _h.content_size) {
            return _fail(errc::corrupt, "zstd: the content is longer than the frame's header says");
        }
        _out_begin = _pos;
        _out_end = _pos + made;
        _pos += made;
        return nullopt;
    }
}

namespace sgcl::inline v1::compress::detail {
    ZstdDefaults::ZstdDefaults() noexcept {
        zstd_build_default(literal, ZstdCode::literal);
        zstd_build_default(offset, ZstdCode::offset);
        zstd_build_default(match, ZstdCode::match);
    }

    void ZstdEntropy::reset() noexcept {
        huf.valid = false;
        literal.valid = offset.valid = match.valid = false;
        rep[0] = 1;
        rep[1] = 4;
        rep[2] = 8;
    }

    void ZstdFrameDecoder::reset() noexcept {
        _stage = Stage::magic;
        _have = 0;
        _frames = 0;
        _taken = 0;
        _out_begin = _out_end = 0;
        error = errc::corrupt;
        error_text = nullptr;
    }

    auto ZstdFrameDecoder::_fail(errc code, const char* text) noexcept -> CodecStatus {
        error = code;
        error_text = text;
        return CodecStatus::failed;
    }
}
