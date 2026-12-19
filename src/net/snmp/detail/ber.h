//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): SNMP's BER (RFC 3417 §8, the
// subset X.690 BER SNMP uses: one-byte tags, definite lengths), written
// from the end of a buffer towards its start (a SEQUENCE's length is known
// when its contents are written) and read in place, every length checked
// against the bytes there once, at its header.
#include <sgcl/core/detail/bytes.h>

#include <cstddef>
#include <cstdint>
#include <vector>

namespace sgcl::inline v1::net::snmp::detail {
    namespace ber {
        inline constexpr uint8_t integer = 0x02;
        inline constexpr uint8_t octet_string = 0x04;
        inline constexpr uint8_t null = 0x05;
        inline constexpr uint8_t oid = 0x06;
        inline constexpr uint8_t sequence = 0x30;
        inline constexpr uint8_t ip_address = 0x40;
        inline constexpr uint8_t counter32 = 0x41;
        inline constexpr uint8_t gauge32 = 0x42;
        inline constexpr uint8_t timeticks = 0x43;
        inline constexpr uint8_t opaque = 0x44;
        inline constexpr uint8_t counter64 = 0x46;
        inline constexpr uint8_t no_such_object = 0x80;
        inline constexpr uint8_t no_such_instance = 0x81;
        inline constexpr uint8_t end_of_mib_view = 0x82;
        // PDUs (RFC 3416 §3)
        inline constexpr uint8_t get = 0xA0;
        inline constexpr uint8_t get_next = 0xA1;
        inline constexpr uint8_t response = 0xA2;
        inline constexpr uint8_t set = 0xA3;
        inline constexpr uint8_t get_bulk = 0xA5;
        inline constexpr uint8_t inform = 0xA6;
        inline constexpr uint8_t trap = 0xA7;
        inline constexpr uint8_t report = 0xA8;
    }

    // A writer from the end: put*() prepend, so a structure is written last
    // field first and its header after its contents. Grows by doubling, the
    // bytes moved to the new end
    class BerWriter {
    public:
        explicit BerWriter(size_t capacity = 256)
        : _b(capacity ? capacity : 16), _at(_b.size()) {
        }

        size_t size() const noexcept {
            return _b.size() - _at;
        }

        const uint8_t* data() const noexcept {
            return _b.data() + _at;
        }

        uint8_t* data() noexcept {
            return _b.data() + _at;
        }

        // the position of the byte `from_end` bytes before the end, as an index of data() once the writing is done
        size_t mark() const noexcept {
            return size();
        }

        void raw(const void* p, size_t n) {
            _room(n);
            _at -= n;
            sgcl::detail::copy_bytes(_b.data() + _at, p, n);
        }

        void byte1(uint8_t v) {
            raw(&v, 1);
        }

        // a header for contents of n bytes already written
        void header(uint8_t tag, size_t n) {
            uint8_t h[6];
            size_t k = 0;
            if (n < 0x80) {
                h[k++] = uint8_t(n);
            } else {
                uint8_t len[4];
                size_t m = 0;
                for (size_t v = n; v; v >>= 8) {
                    len[m++] = uint8_t(v);
                }
                h[k++] = uint8_t(0x80 | m);
                while (m) {
                    h[k++] = len[--m];
                }
            }
            raw(h, k);
            byte1(tag);
        }

        // a constructed value: its header over everything written since `mark`
        void close(uint8_t tag, size_t mark) {
            header(tag, size() - mark);
        }

        void octets(uint8_t tag, const void* p, size_t n) {
            raw(p, n);
            header(tag, n);
        }

        // INTEGER (two's complement, fewest bytes)
        void integer(int64_t v, uint8_t tag = ber::integer) {
            uint8_t b[8];
            for (int i = 0; i < 8; ++i) {
                b[i] = uint8_t(uint64_t(v) >> (56 - 8 * i));
            }
            size_t s = 0;
            while (s < 7 && ((b[s] == 0x00 && !(b[s + 1] & 0x80)) || (b[s] == 0xFF && (b[s + 1] & 0x80)))) {
                ++s;
            }
            raw(b + s, 8 - s);
            header(tag, 8 - s);
        }

        // an unsigned number under an application tag (Counter32, Gauge32, TimeTicks, Counter64): a leading zero
        // byte when its top bit is set
        void unsigned_value(uint8_t tag, uint64_t v) {
            uint8_t b[9];
            size_t n = 0;
            do {
                b[8 - n] = uint8_t(v);
                ++n;
                v >>= 8;
            } while (v);
            if (b[9 - n] & 0x80) {
                b[8 - n] = 0;
                ++n;
            }
            raw(b + 9 - n, n);
            header(tag, n);
        }

        void null(uint8_t tag = ber::null) {
            header(tag, 0);
        }

        std::vector<uint8_t> take() {
            return std::vector<uint8_t>(_b.begin() + long(_at), _b.end());
        }

    private:
        void _room(size_t n) {
            if (_at >= n) {
                return;
            }
            const size_t used = size();
            size_t cap = _b.size();
            while (cap - used < n) {
                cap *= 2;
            }
            std::vector<uint8_t> grown(cap);
            sgcl::detail::copy_bytes(grown.data() + cap - used, _b.data() + _at, used);
            _b.swap(grown);
            _at = cap - used;
        }

        std::vector<uint8_t> _b;
        size_t _at;
    };

    // A TLV read in place
    struct BerItem {
        uint8_t tag = 0;
        const uint8_t* p = nullptr;   // the contents
        size_t n = 0;
        size_t header = 0;            // the header's bytes (tag and length)
    };

    class BerReader {
    public:
        BerReader(const uint8_t* p, size_t n) noexcept
        : _p(p), _n(n) {
        }

        bool empty() const noexcept {
            return _at >= _n;
        }

        size_t offset() const noexcept {
            return _at;
        }

        // the next TLV: a one-byte tag (not 0x1F's long form), a definite length of at most 4 bytes (BER's
        // indefinite form is no SNMP's), the contents within what is left; false otherwise
        bool next(BerItem& out) noexcept {
            if (_n - _at < 2) {
                return false;
            }
            const uint8_t tag = _p[_at];
            if ((tag & 0x1F) == 0x1F) {
                return false;
            }
            size_t at = _at + 1;
            size_t len = _p[at++];
            if (len & 0x80) {
                const size_t k = len & 0x7F;
                if (k == 0 || k > 4 || _n - at < k) {
                    return false;
                }
                len = 0;
                for (size_t i = 0; i < k; ++i) {
                    len = len << 8 | _p[at + i];
                }
                at += k;
            }
            if (len > _n - at) {
                return false;
            }
            out.tag = tag;
            out.p = _p + at;
            out.n = len;
            out.header = at - _at;
            _at = at + len;
            return true;
        }

        bool next(uint8_t tag, BerItem& out) noexcept {
            return next(out) && out.tag == tag;
        }

    private:
        const uint8_t* _p;
        size_t _n;
        size_t _at = 0;
    };

    // An INTEGER's contents as a signed number of at most 64 bits (false past it, or empty)
    inline bool ber_int(const BerItem& it, int64_t& out) noexcept {
        if (it.n == 0 || it.n > 8) {
            return false;
        }
        int64_t v = (it.p[0] & 0x80) ? -1 : 0;
        for (size_t i = 0; i < it.n; ++i) {
            v = int64_t(uint64_t(v) << 8 | it.p[i]);
        }
        out = v;
        return true;
    }

    // An unsigned number's contents (a leading zero allowed) of at most `bits` bits
    inline bool ber_uint(const BerItem& it, unsigned bits, uint64_t& out) noexcept {
        if (it.n == 0 || it.n > 9) {
            return false;
        }
        size_t i = 0;
        if (it.n == 9) {
            if (it.p[0] != 0) {
                return false;
            }
            i = 1;
        }
        uint64_t v = 0;
        for (; i < it.n; ++i) {
            v = v << 8 | it.p[i];
        }
        if (bits < 64 && (v >> bits) != 0) {
            return false;
        }
        out = v;
        return true;
    }

    // An INTEGER within [lo, hi]
    inline bool ber_int_in(const BerItem& it, int64_t lo, int64_t hi, int64_t& out) noexcept {
        return it.tag == ber::integer && ber_int(it, out) && out >= lo && out <= hi;
    }
}
