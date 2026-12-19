//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of src/codec/detail/tiff_codecs.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/detail/bytes.h>
#include <src/codec/detail/tiff_codecs.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>

namespace sgcl::inline v1::codec::detail::tiff_codec {
    size_t unpackbits(const uint8_t* in, size_t n, uint8_t* out, size_t cap) noexcept {
        size_t i = 0, o = 0;
        while (i < n && o < cap) {
            const int c = int8_t(in[i++]);
            if (c >= 0) {
                const size_t k = std::min({size_t(c) + 1, n - i, cap - o});
                sgcl::detail::copy_bytes(out + o, in + i, k);
                i += size_t(c) + 1;
                o += k;
            } else if (c != -128) {
                if (i >= n) {
                    break;
                }
                const size_t k = std::min(size_t(1 - c), cap - o);
                sgcl::detail::fill_bytes(out + o, in[i++], k);
                o += k;
            }
        }
        return o;
    }

    void packbits(const uint8_t* in, size_t n, std::vector<uint8_t>& out) {
        size_t i = 0;
        while (i < n) {
            size_t run = 1;
            while (i + run < n && run < 128 && in[i + run] == in[i]) {
                ++run;
            }
            if (run >= 2) {
                out.push_back(uint8_t(int8_t(1 - int(run))));
                out.push_back(in[i]);
                i += run;
                continue;
            }
            size_t lit = 1;
            while (i + lit < n && lit < 128 && !(i + lit + 1 < n && in[i + lit] == in[i + lit + 1])) {
                ++lit;
            }
            out.push_back(uint8_t(lit - 1));
            out.insert(out.end(), in + i, in + i + lit);
            i += lit;
        }
    }

    size_t unlzw(const uint8_t* in, size_t n, uint8_t* out, size_t cap, bool& ok) noexcept {
        ok = true;
        if (cap == 0) {
            return 0;   // nothing wanted: the first code would be written before o < cap is tested
        }
        struct Entry {
            uint32_t at;       // where the string lies in out
            uint32_t length;
        };
        std::unique_ptr<Entry[]> table(new Entry[4096]);
        unsigned next = 258, width = 9;
        int prev = -1;
        uint32_t prev_at = 0, prev_length = 0;
        uint64_t bits = 0;
        unsigned count = 0;
        size_t i = 0, o = 0;
        for (;;) {
            if (count < width) {
                // refill whole bytes: up to 56 bits held
                while (count <= 56 && i < n) {
                    bits = bits << 8 | in[i++];
                    count += 8;
                }
                if (count < width) {
                    return o;
                }
            }
            const unsigned code = unsigned(bits >> (count - width)) & ((1u << width) - 1);
            count -= width;
            if (code == 256) {
                next = 258;
                width = 9;
                prev = -1;
                continue;
            }
            if (code == 257) {
                return o;
            }
            const uint32_t at = uint32_t(o);
            uint32_t length;
            if (code < 256) {
                out[o] = uint8_t(code);
                length = 1;
            } else if (code < next) {
                const Entry e = table[code];
                length = e.length;
                const size_t k = std::min<size_t>(length, cap - o);
                // the string lies wholly before o: no overlap
                sgcl::detail::copy_bytes(out + o, out + e.at, k);
            } else if (code == next && prev >= 0) {
                // the string before and its own first byte
                length = prev_length + 1;
                const size_t k = std::min<size_t>(prev_length, cap - o);
                sgcl::detail::copy_bytes(out + o, out + prev_at, k);
                if (o + prev_length < cap) {
                    out[o + prev_length] = out[prev_at];
                }
            } else {
                ok = false;
                return o;
            }
            if (prev >= 0 && next < 4096) {
                table[next] = Entry{prev_at, prev_length + 1};
                ++next;
            }
            o = std::min<size_t>(o + length, cap);
            if (o >= cap) {
                return o;
            }
            prev = int(code);
            prev_at = at;
            prev_length = length;
            width = lzw_width(next);
        }
    }

    void LzwWriter::write(const uint8_t* p, size_t n, std::vector<uint8_t>& out) {
        if (!_started) {
            _started = true;
            _put(256, out);
        }
        for (size_t i = 0; i < n; ++i) {
            const uint32_t b = p[i];
            if (_current < 0) {
                _current = int(b);
                continue;
            }
            const uint32_t key = uint32_t(_current) << 8 | b;
            uint32_t s = (key ^ key >> 8) & (Slots - 1);
            uint32_t f;
            while ((f = _slots[s]) != 0 && (f >> 12) != key) {
                s = (s + 1) & (Slots - 1);
            }
            if (f) {
                _current = int(f & 4095);
                continue;
            }
            _put(uint32_t(_current), out);
            _slots[s] = key << 12 | _next;
            ++_next;
            if (_next >= 4094) {
                // the table full: a clear code at the width the decoder
                // reads it with, then the table anew
                _put(256, out);
                _clear_table();
            }
            _current = int(b);
        }
    }

    void LzwWriter::finish(std::vector<uint8_t>& out) {
        if (!_started) {
            _started = true;
            _put(256, out);
        }
        if (_current >= 0) {
            _put(uint32_t(_current), out);
            ++_next;   // the decoder makes an entry on this code too
            _current = -1;
        }
        _put(257, out);
        if (_count) {
            out.push_back(uint8_t(_bits << (8 - _count)));
        }
        _bits = 0;
        _count = 0;
    }

    void LzwWriter::_put(uint32_t code, std::vector<uint8_t>& out) {
        const unsigned width = lzw_width(_next == 258 ? 258 : _next - 1);
        _bits = _bits << width | code;
        _count += width;
        while (_count >= 8) {
            _count -= 8;
            out.push_back(uint8_t(_bits >> _count));
        }
    }
}
