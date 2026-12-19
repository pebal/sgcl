//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/string.h>
#include <src/codec/detail/input.h>
#include <src/codec/detail/vp8l_simd.h>
#include <sgcl/codec/error.h>
#include <sgcl/core/detail/bytes.h>

#include <algorithm>
#include <cstddef>
#include <cstdlib>
#include <cstdint>
#include <cstring>
#include <initializer_list>
#include <vector>

namespace sgcl::inline v1::codec::detail {
    // The bits of a VP8L bitstream (RFC 9649 §3), least significant first,
    // read from an input of MemoryInput's shape: `size` bytes from where it
    // stands, never past them. Memory is read in place; a stream through
    // its input's block, no copy of the chunk. Bits past the chunk read as
    // zeros and are counted; overrun() says whether any was used (the data
    // ended before the image did).
    template<class Input>
    class Vp8lBits {
    public:
        static constexpr bool Nothrow = NothrowInput<Input>;

        SGCL_INLINE_HOT Vp8lBits(Input& in, uint64_t size) noexcept
        : _in(in), _left(size) {
        }

        // At least 32 bits held (zeros past the end)
        void fill() noexcept(Nothrow) {
            if (_nbits >= 32) {
                return;
            }
            if (_e - _p >= 8) {
                uint64_t v;
                std::memcpy(&v, _p, 8);
                _val |= v << _nbits;
                const unsigned take = (63 - _nbits) >> 3;
                _p += take;
                _nbits += take * 8;
                _val &= (uint64_t(1) << _nbits) - 1;   // the bytes past them are loaded again
                return;
            }
            _fill_slow();
        }

        SGCL_INLINE_HOT uint32_t bits(unsigned n) noexcept(Nothrow) {
            fill();
            const uint32_t r = uint32_t(_val) & ((uint32_t(1) << n) - 1);
            _val >>= n;
            _nbits -= n;
            return r;
        }

        // The low bits held, for a table lookup; skip() takes them
        SGCL_INLINE_HOT uint64_t peek() const noexcept {
            return _val;
        }

        SGCL_INLINE_HOT void skip(unsigned n) noexcept {
            _val >>= n;
            _nbits -= n;
        }

        // The bits of the chunk not read yet: held, peeked and still to
        // come (the zeros past the end not counted)
        SGCL_INLINE_HOT uint64_t bits_left() const noexcept {
            return (uint64_t(_e - _p) + _left) * 8 + (_nbits > _padded ? _nbits - _padded : 0);
        }

        SGCL_INLINE_HOT bool overrun() const noexcept {
            return _padded > _nbits;
        }

        // The input failed (a stream's error), or ended before the chunk
        SGCL_INLINE_HOT bool failed() const noexcept {
            return _failed;
        }

        SGCL_INLINE_HOT bool truncated() const noexcept {
            return _truncated;
        }

        // Done with the chunk: its bytes not read yet taken from the input
        // (the bits held and not used are dropped); false when the input
        // failed or ended on the way
        bool finish() noexcept(Nothrow) {
            _in.consume(size_t(_e - _span));   // the whole span peeked: what is held and what is not read yet
            _span = _p = _e;
            while (_left) {
                const uint8_t* q;
                size_t got;
                if (!_in.peek(size_t(std::min<uint64_t>(_left, uint64_t(1) << 30)), q, got)) {
                    _failed = true;
                    return false;
                }
                if (!got) {
                    _truncated = true;
                    return false;
                }
                _in.consume(got);
                _left -= got;
            }
            return true;
        }

    private:
        void _fill_slow() noexcept(Nothrow) {
            while (_nbits <= 56) {
                if (_p < _e) {
                    _val |= uint64_t(*_p++) << _nbits;
                    _nbits += 8;
                    continue;
                }
                if (_left && !_failed && !_truncated) {
                    _in.consume(size_t(_e - _span));
                    const uint8_t* q;
                    size_t got;
                    if (!_in.peek(size_t(std::min<uint64_t>(_left, uint64_t(1) << 30)), q, got)) {
                        _failed = true;
                    } else if (!got) {
                        _truncated = true;
                    } else {
                        _span = _p = q;
                        _e = q + got;
                        _left -= got;
                        continue;
                    }
                    _span = _p = _e;
                }
                // past the chunk: zeros, counted
                _nbits += 8;
                _padded += 8;
            }
        }

        Input& _in;
        uint64_t _val = 0;
        unsigned _nbits = 0;
        unsigned _padded = 0;
        const uint8_t* _span = nullptr;   // the bytes peeked and not consumed yet
        const uint8_t* _p = nullptr;
        const uint8_t* _e = nullptr;
        uint64_t _left;                   // the chunk's bytes not peeked yet
        bool _failed = false;
        bool _truncated = false;
    };

    // A prefix code of VP8L as a table of two levels: 256 entries for the
    // code's first 8 bits, and for longer codes a table of the rest under
    // each first-8-bit prefix that has them. An entry: the symbol (bits
    // 0-15), the bits taken at its level (16-23), and bit 24 when it points
    // to a table of the second level (the symbol then its offset, the bits
    // the width of its index). A code of one symbol takes no bits.
    namespace vp8l {
        inline constexpr uint32_t Pointer = uint32_t(1) << 24;
        inline constexpr unsigned MaxLength = 15;

        SGCL_INLINE_HOT uint32_t entry(uint32_t value, unsigned len) noexcept {
            return value | uint32_t(len) << 16;
        }

        // The canonical code of the lengths (0: no symbol), appended to
        // `table`; false when the lengths are not a whole tree (one symbol
        // is whole) or name no symbol. With `single` (an offset a symbol,
        // UINT32_MAX for none), a code of one symbol whose table is made
        // already takes that table: its 256 entries depend on the symbol
        // alone
        SGCL_API bool build(const uint8_t* lengths, unsigned n, std::vector<uint32_t>& table, uint32_t& offset, uint32_t& mask, uint32_t* single = nullptr) noexcept;

        // The symbol at the bits held (at least 15 of them); `mask` the
        // first level's index (build's: 0 for a code of one symbol, up to
        // 0xff, which a code with a second level has)
        template<class Bits>
        inline uint32_t read_symbol(const uint32_t* t, Bits& b, uint32_t mask) noexcept {
            const uint64_t v = b.peek();
            uint32_t e = t[v & mask];
            if (e & Pointer) {
                const unsigned width = (e >> 16) & 0xff;
                e = t[(e & 0xffff) + ((v >> 8) & ((uint32_t(1) << width) - 1))];
                b.skip(8 + ((e >> 16) & 0xff));
            } else {
                b.skip((e >> 16) & 0xff);
            }
            return e & 0xffff;
        }

        // The (xi, yi) of distance codes 1 to 120 (RFC 9649 §3.6.2.2.1):
        // xi to the left, yi up
        inline constexpr int8_t DistanceMap[120][2] = {
            {0, 1},  {1, 0},  {1, 1},  {-1, 1}, {0, 2},  {2, 0},  {1, 2},  {-1, 2}, {2, 1},  {-2, 1}, {2, 2},  {-2, 2}, {0, 3},
            {3, 0},  {1, 3},  {-1, 3}, {3, 1},  {-3, 1}, {2, 3},  {-2, 3}, {3, 2},  {-3, 2}, {0, 4},  {4, 0},  {1, 4},  {-1, 4},
            {4, 1},  {-4, 1}, {3, 3},  {-3, 3}, {2, 4},  {-2, 4}, {4, 2},  {-4, 2}, {0, 5},  {3, 4},  {-3, 4}, {4, 3},  {-4, 3},
            {5, 0},  {1, 5},  {-1, 5}, {5, 1},  {-5, 1}, {2, 5},  {-2, 5}, {5, 2},  {-5, 2}, {4, 4},  {-4, 4}, {3, 5},  {-3, 5},
            {5, 3},  {-5, 3}, {0, 6},  {6, 0},  {1, 6},  {-1, 6}, {6, 1},  {-6, 1}, {2, 6},  {-2, 6}, {6, 2},  {-6, 2}, {4, 5},
            {-4, 5}, {5, 4},  {-5, 4}, {3, 6},  {-3, 6}, {6, 3},  {-6, 3}, {0, 7},  {7, 0},  {1, 7},  {-1, 7}, {5, 5},  {-5, 5},
            {7, 1},  {-7, 1}, {4, 6},  {-4, 6}, {6, 4},  {-6, 4}, {2, 7},  {-2, 7}, {7, 2},  {-7, 2}, {3, 7},  {-3, 7}, {7, 3},
            {-7, 3}, {5, 6},  {-5, 6}, {6, 5},  {-6, 5}, {8, 0},  {4, 7},  {-4, 7}, {7, 4},  {-7, 4}, {8, 1},  {8, 2},  {6, 6},
            {-6, 6}, {8, 3},  {5, 7},  {-5, 7}, {7, 5},  {-7, 5}, {8, 4},  {6, 7},  {-6, 7}, {7, 6},  {-7, 6}, {8, 5},  {7, 7},
            {-7, 7}, {8, 6},  {8, 7}};

        inline constexpr uint8_t CodeLengthOrder[19] = {17, 18, 0, 1, 2, 3, 4, 5, 16, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15};

        SGCL_INLINE_HOT uint32_t div_round_up(uint32_t n, unsigned bits) noexcept {
            return (n + (uint32_t(1) << bits) - 1) >> bits;
        }
    }

    // The header of a VP8L bitstream: the signature 0x2F, the size (14 bits
    // each, minus one), alpha_is_used, the version (0). Read from its first
    // 5 bytes; false when they are not one
    struct Vp8lHeader {
        uint32_t width = 0;
        uint32_t height = 0;
        bool alpha = false;

        SGCL_API bool parse(const uint8_t* p) noexcept;
    };

    // The decoder of a VP8L image (RFC 9649 §3): the transforms, the
    // entropy-coded image (prefix codes, meta prefix codes, LZ77 back
    // references, the color cache), the inverse transforms last read first.
    // The pixels come out as ARGB words, in pixels(): the decoder's own
    // buffer, or a target the caller makes (an rgba8 image's pixels, which
    // the words then fill: memory survey E6, no buffer of the image's size
    // beside the image). A large image's first sixteenth of pixels is
    // gathered in a buffer of its own, which grows with them (doubling), and
    // the image's room made only then (DESIGN 560's rule a, 561 (3);
    // quality-1 Q11: a header of 16383 × 16383 over a few bytes set aside
    // 1 GB before its first pixel). An ALPH chunk's image (decode_alpha)
    // whose pixels are their green alone (no color cache, red, blue and
    // alpha codes of one symbol, no transform but the color indexing one:
    // what an encoder of alpha writes) is decoded a byte a pixel into the
    // alpha plane, libwebp's 8-bit path, not into ARGB words beside it.
    // Its buffers (the codes' tables, the transforms' images, its own
    // pixels) are unmanaged and kept from one image to the next (the frames
    // of an animation).
    // Where a VP8L decoder's main image goes: make(context) gives width ×
    // height words, called once, when the pixels need their room; none: the
    // decoder's own buffer
    struct Vp8lTarget {
        uint32_t* (*make)(void* context) = nullptr;
        void* context = nullptr;
    };

    class Vp8lDecoder {
    public:
        using Target = Vp8lTarget;

        // Images of more pixels gather their first sixteenth before their
        // room is made (Q11)
        static constexpr size_t StageAbove = size_t(1) << 16;

        // The pixels, the codes and the transforms' data let go of (the
        // frames read to their end, or failed)
        SGCL_API void release() noexcept;

        // The image of a VP8L chunk of `size` bytes whose header (5 bytes)
        // is read already, the input standing after it: false with the
        // error in `err`
        template<class Input>
        bool decode(Input& in, uint64_t size, uint32_t width, uint32_t height, optional<error>& err, uint64_t at, Target target = {}) noexcept(NothrowInput<Input>) {
            _target = target;
            _plane = nullptr;
            return _decode(in, size, width, height, err, at);
        }

        // An ALPH chunk's image (the alpha its green) into `plane`, width ×
        // height bytes: through the 8-bit path where the image allows it,
        // else as ARGB words, their green taken
        template<class Input>
        bool decode_alpha(Input& in, uint64_t size, uint32_t width, uint32_t height, uint8_t* plane, optional<error>& err, uint64_t at) noexcept(NothrowInput<Input>) {
            _target = Target{};
            _plane = plane;
            if (!_decode(in, size, width, height, err, at)) {
                return false;
            }
            if (!_eight) {
                const uint32_t* g = _out;
                const size_t n = size_t(width) * height;
                for (size_t i = 0; i < n; ++i) {
                    plane[i] = uint8_t(g[i] >> 8);
                }
            }
            return true;
        }

        // The pixels of the last image, width × height ARGB words (not after
        // decode_alpha's 8-bit path)
        SGCL_INLINE_HOT const uint32_t* pixels() const noexcept {
            return _out;
        }

    private:
        template<class Input>
        bool _decode(Input& in, uint64_t size, uint32_t width, uint32_t height, optional<error>& err, uint64_t at) noexcept(NothrowInput<Input>) {
            Vp8lBits<Input> b(in, size);
            _width = width;
            _height = height;
            _at = at;
            _out = nullptr;
            _eight = false;
            bool ok = _image(b, err);
            if (ok) {
                ok = b.finish();
            }
            if (!ok) {
                if (b.failed()) {
                    err = *in.failure;
                } else if (b.truncated() || b.overrun()) {
                    err = error(errc::unexpected_end, in.offset(), "webp: the VP8L data ends before the image");
                }
                return false;
            }
            return true;
        }

        struct Transform {
            unsigned type;
            unsigned bits;      // size_bits (0, 1), width_bits (3)
            uint32_t xsize;     // the width the transform was read at
            std::vector<uint32_t> data;
        };

        // A group of five codes: green (with lengths and the cache), red,
        // blue, alpha, distance; offsets into _tables
        struct Group {
            uint32_t code[5];
            uint32_t mask[5];   // each code's first level (vp8l::build)
        };

        // An error of the bitstream, at the offset of its chunk
        template<class Bits>
        bool _fail(Bits& b, optional<error>& err, errc code, const char* what) noexcept {
            (void)b;
            err = error(code, _at, string(what));
            return false;
        }

        template<class Bits>
        bool _image(Bits& b, optional<error>& err) noexcept(Bits::Nothrow) {
            uint32_t xsize = _width;
            unsigned seen = 0;
            _transforms_used = 0;
            while (b.bits(1)) {
                const unsigned type = b.bits(2);
                if (seen & (1u << type)) {
                    return _fail(b, err, errc::corrupt, "webp: a VP8L transform used twice");
                }
                seen |= 1u << type;
                Transform& t = _transforms[_transforms_used++];
                t.type = type;
                t.xsize = xsize;
                if (type == 0 || type == 1) {
                    t.bits = b.bits(3) + 2;
                    const uint32_t w = vp8l::div_round_up(xsize, t.bits), h = vp8l::div_round_up(_height, t.bits);
                    t.data.resize(size_t(w) * h);
                    if (!_stream(b, err, w, h, false, t.data.data())) {
                        return false;
                    }
                } else if (type == 3) {
                    const uint32_t colors = b.bits(8) + 1;
                    t.bits = colors > 16 ? 0 : colors > 4 ? 1 : colors > 2 ? 2 : 3;
                    t.data.assign(256, 0);
                    if (!_stream(b, err, colors, 1, false, t.data.data())) {
                        return false;
                    }
                    for (uint32_t i = 1; i < colors; ++i) {
                        t.data[i] = vp8l::add_pixels(t.data[i], t.data[i - 1]);
                    }
                    xsize = vp8l::div_round_up(xsize, t.bits);
                }
                if (b.overrun()) {
                    return _fail(b, err, errc::unexpected_end, "webp: the VP8L data ends in a transform");
                }
            }
            // the 8-bit path of an alpha image: no transform, or the color
            // indexing one alone (its indices in the green)
            const bool eight = _plane && (_transforms_used == 0 || (_transforms_used == 1 && _transforms[0].type == 3));
            if (!_stream(b, err, xsize, _height, true, nullptr, eight)) {
                return false;
            }
            if (_eight) {
                if (_transforms_used == 1) {
                    _unpack_alpha(_transforms[0], _plane);
                }
                return true;
            }
            for (unsigned i = _transforms_used; i-- > 0;) {
                _inverse(_transforms[i]);
            }
            return true;
        }

        // The main image's room: the target's, or the decoder's own buffer;
        // counted for the fuzzing's memory mode (input.h: note_output)
        uint32_t* _final_room() noexcept {
            const size_t n = size_t(_width) * _height;
            if (_target.make) {
                _out = _target.make(_target.context);
            } else {
                _pixels.resize(n);
                _out = _pixels.data();
            }
            note_output(n * 4);
            return _out;
        }

        // The prefix codes of one entropy-coded image: `groups` groups, only
        // those `used` built (the others read and checked, then dropped)
        template<class Bits>
        bool _codes(Bits& b, optional<error>& err, uint32_t groups, unsigned cache_bits) noexcept(Bits::Nothrow) {
            _tables.clear();
            _groups.clear();
            _groups.resize(groups);
            // room for the groups used, as many as the chunk's bits left can
            // hold (a group's five codes take 20 bits at least) and 64 more,
            // 32 at most (then growing as the codes come: codes of one
            // symbol share their tables, quality-1 Q12): a first level as
            // wide as a code's longest length (1 entry for one symbol, 2 for
            // two, 256 at most) and some second-level ones, one allocation for an
            // image of few groups (the code of code lengths is built past
            // them and dropped). The entropy image names up to
            // 65536 groups in a few bytes each: room for all of them set
            // aside before their codes came was 369 MB whatever the data; a
            // file cut short of its codes now sets aside what it has
            const size_t used = _used.empty() ? groups : size_t(std::count(_used.begin(), _used.end(), uint8_t(1)));
            const uint64_t can = 64 + b.bits_left() / 20;
            _tables.reserve(size_t(std::min<uint64_t>({used, can, 32})) * (256 + 128) + 512);
            const unsigned sizes[5] = {256 + 24 + (cache_bits ? 1u << cache_bits : 0u), 256, 256, 256, 40};
            // the codes of one symbol share a table a symbol (Q12: 300 groups
            // in 3442 bytes made 1.8 MB of tables, most of them of one
            // symbol); a group dropped records none
            _single.assign(256 + 24 + 2048, UINT32_MAX);
            for (uint32_t g = 0; g < groups; ++g) {
                const size_t mark = _tables.size();
                uint32_t* single = _used.empty() || _used[g] ? _single.data() : nullptr;
                for (unsigned k = 0; k < 5; ++k) {
                    if (!_code(b, err, sizes[k], _groups[g].code[k], _groups[g].mask[k], single)) {
                        return false;
                    }
                }
                if (!_used.empty() && !_used[g]) {
                    _tables.resize(mark);
                }
            }
            return true;
        }

        // One prefix code: simple (one or two symbols) or normal (its
        // lengths through the code of code lengths)
        template<class Bits>
        bool _code(Bits& b, optional<error>& err, unsigned alphabet, uint32_t& offset, uint32_t& mask, uint32_t* single) noexcept(Bits::Nothrow) {
            uint8_t lengths[256 + 24 + 2048] = {};
            if (b.bits(1)) {
                // a symbol past the alphabet (a distance's of 40..255) is
                // no symbol of the code, as libwebp reads it
                const unsigned count = b.bits(1) + 1;
                const unsigned first = b.bits(1 + 7 * b.bits(1));
                if (first < alphabet) {
                    lengths[first] = 1;
                }
                if (count == 2) {
                    const unsigned second = b.bits(8);
                    if (second < alphabet) {
                        lengths[second] = 1;
                    }
                }
            } else {
                uint8_t cl[19] = {};
                const unsigned n = 4 + b.bits(4);
                for (unsigned i = 0; i < n; ++i) {
                    cl[vp8l::CodeLengthOrder[i]] = uint8_t(b.bits(3));
                }
                const size_t mark = _tables.size();
                uint32_t cl_offset, cl_mask;
                if (!vp8l::build(cl, 19, _tables, cl_offset, cl_mask)) {
                    return _fail(b, err, errc::corrupt, "webp: a VP8L code of code lengths that is not a tree");
                }
                unsigned max_symbol = alphabet;
                if (b.bits(1)) {
                    const unsigned nbits = 2 + 2 * b.bits(3);
                    max_symbol = 2 + b.bits(nbits);
                    if (max_symbol > alphabet) {
                        return _fail(b, err, errc::corrupt, "webp: a VP8L max_symbol past its alphabet");
                    }
                }
                unsigned prev = 8;
                unsigned s = 0;
                while (s < alphabet) {
                    if (max_symbol-- == 0) {
                        break;
                    }
                    b.fill();
                    const unsigned c = vp8l::read_symbol(_tables.data() + cl_offset, b, cl_mask);
                    if (c < 16) {
                        lengths[s++] = uint8_t(c);
                        if (c) {
                            prev = c;
                        }
                        continue;
                    }
                    unsigned repeat;
                    uint8_t value = 0;
                    if (c == 16) {
                        repeat = 3 + b.bits(2);
                        value = uint8_t(prev);
                    } else if (c == 17) {
                        repeat = 3 + b.bits(3);
                    } else {
                        repeat = 11 + b.bits(7);
                    }
                    if (s + repeat > alphabet) {
                        return _fail(b, err, errc::corrupt, "webp: VP8L code lengths past the alphabet");
                    }
                    sgcl::detail::fill_bytes(lengths + s, value, repeat);
                    s += repeat;
                }
                _tables.resize(mark);
            }
            if (b.overrun()) {
                return _fail(b, err, errc::unexpected_end, "webp: the VP8L data ends in a prefix code");
            }
            if (!vp8l::build(lengths, alphabet, _tables, offset, mask, single)) {
                return _fail(b, err, errc::corrupt, "webp: a VP8L prefix code that is not a tree");
            }
            return true;
        }

        // An entropy-coded image of xsize × ysize into dst: the color cache,
        // the meta prefix codes (the main image only), the codes, the pixels
        // (main: dst nullptr, the room made as the pixels come: _final_room,
        // gathered first when large; eight: the alpha plane's 8-bit path
        // where the codes allow it, _eight set)
        template<class Bits>
        bool _stream(Bits& b, optional<error>& err, uint32_t xsize, uint32_t ysize, bool main, uint32_t* dst, bool eight = false) noexcept(Bits::Nothrow) {
            unsigned cache_bits = 0;
            if (b.bits(1)) {
                cache_bits = b.bits(4);
                if (cache_bits < 1 || cache_bits > 11) {
                    return _fail(b, err, errc::corrupt, "webp: VP8L color cache bits outside 1..11");
                }
            }
            uint32_t groups = 1;
            unsigned prefix_bits = 0;
            uint32_t prefix_width = 0;
            _used.clear();
            if (main && b.bits(1)) {
                prefix_bits = b.bits(3) + 2;
                prefix_width = vp8l::div_round_up(xsize, prefix_bits);
                const uint32_t prefix_height = vp8l::div_round_up(ysize, prefix_bits);
                _entropy.resize(size_t(prefix_width) * prefix_height);
                // the entropy image: a stream that is not the main one, which
                // has no meta prefix codes and so no image of its own (the
                // format's: only the main image reads the bit), two levels
                // whatever the file; 128 KB: CodecRecursionRows.LosslessWebpOnASmallStack
                // rules-lint: ok depth 2, only the main image's stream (main) reads an entropy image, a stream with main false
                if (!_stream(b, err, prefix_width, prefix_height, false, _entropy.data())) {
                    return false;
                }
                uint32_t most = 0;
                for (auto& e : _entropy) {
                    e = (e >> 8) & 0xffff;
                    most = std::max(most, e);
                }
                groups = most + 1;
                // a group's five codes take 20 bits at least (a code of one
                // symbol 4): groups the chunk's bits left cannot hold end
                // in a prefix code, as reading them would, before their
                // room is made (fuzzing: 2146 bytes naming 65411 groups set
                // aside 1.4 MB first)
                if (uint64_t(groups) * 20 > b.bits_left()) {
                    return _fail(b, err, errc::unexpected_end, "webp: the VP8L data ends in a prefix code");
                }
                _used.assign(groups, 0);
                for (uint32_t e : _entropy) {
                    _used[e] = 1;
                }
            }
            if (!_codes(b, err, groups, cache_bits)) {
                return false;
            }
            _cache.assign(cache_bits ? size_t(1) << cache_bits : 0, 0);
            if (eight && cache_bits == 0 && _green_alone(groups)) {
                _eight = true;
                Room<uint8_t> room{_plane, size_t(xsize) * ysize};
                return _pixels_of(b, err, xsize, ysize, room, prefix_bits, prefix_width, cache_bits);
            }
            if (!main) {
                Room<uint32_t> room{dst, size_t(xsize) * ysize};
                return _pixels_of(b, err, xsize, ysize, room, prefix_bits, prefix_width, cache_bits);
            }
            const size_t total = size_t(xsize) * ysize;
            Room<uint32_t> room;
            room.main = true;
            if (size_t(_width) * _height <= StageAbove) {
                room.dst = _final_room();
                room.end = total;
            } else {
                room.stage_most = std::max<size_t>(total / 16, 1);
            }
            room.total = total;
            return _pixels_of(b, err, xsize, ysize, room, prefix_bits, prefix_width, cache_bits);
        }

        // Where the pixels go: [dst, dst + end), grown for the main image
        // (the gathered first sixteenth, then the room itself)
        template<class P>
        struct Room {
            P* dst = nullptr;
            size_t end = 0;
            size_t total = 0;
            size_t stage_most = 0;   // the gathering's most pixels (0: none)
            bool main = false;
        };

        // Room for the pixels up to `need`, the pos decoded kept: the
        // gathering doubled up to its most, then the image's room, the
        // pixels gathered copied there
        bool _grow(Room<uint32_t>& r, size_t pos, size_t need) noexcept {
            if (!r.main) {
                return false;
            }
            if (!_out && need <= r.stage_most) {
                const size_t was = _stage.size();
                _stage.resize(std::min(r.stage_most, std::max({need, 2 * was, size_t(4096)})));
                note_output((_stage.size() - was) * 4);
                r.dst = _stage.data();
                r.end = _stage.size();
                return true;
            }
            uint32_t* room = _final_room();
            if (pos) {
                sgcl::detail::copy_bytes(room, r.dst, pos * 4);
            }
            std::vector<uint32_t>().swap(_stage);
            r.dst = room;
            r.end = r.total;
            return true;
        }

        bool _grow(Room<uint8_t>&, size_t, size_t) noexcept {
            return false;
        }

        // Whether every group's red, blue and alpha codes are of one symbol
        // (no bits): its pixels then their green alone
        bool _green_alone(uint32_t groups) const noexcept {
            const uint32_t* t = _tables.data();
            for (uint32_t g = 0; g < groups; ++g) {
                if (!_used.empty() && !_used[g]) {
                    continue;
                }
                for (unsigned k : {1u, 2u, 3u}) {
                    const uint32_t e = t[_groups[g].code[k]];
                    if ((e & vp8l::Pointer) || ((e >> 16) & 0xff) != 0) {
                        return false;
                    }
                }
            }
            return true;
        }

        template<class Bits, class P>
        bool _pixels_of(Bits& b, optional<error>& err, uint32_t xsize, uint32_t ysize, Room<P>& room, unsigned prefix_bits, uint32_t prefix_width, unsigned cache_bits) noexcept(Bits::Nothrow) {
            constexpr bool Words = sizeof(P) == 4;   // ARGB words; else the green alone (decode_alpha's 8-bit path)
            const size_t total = size_t(xsize) * ysize;
            const uint32_t* t = _tables.data();
            uint32_t* cache = _cache.data();
            const unsigned cache_shift = 32 - cache_bits;
            const uint32_t mask = prefix_bits ? (uint32_t(1) << prefix_bits) - 1 : 0xffffffffu;
            auto group_at = [&](uint32_t x, uint32_t y) -> const Group& {
                return prefix_bits ? _groups[_entropy[size_t(y >> prefix_bits) * prefix_width + (x >> prefix_bits)]] : _groups[0];
            };
            const Group* g = &group_at(0, 0);
            size_t pos = 0;
            size_t cached = 0;   // the pixels before it are in the cache
            uint32_t x = 0, y = 0;
            P* dst = room.dst;
            auto to_cache = [&](size_t upto) {
                if constexpr (Words) {
                    if (cache_bits) {
                        for (; cached < upto; ++cached) {
                            const uint32_t v = dst[cached];
                            cache[(0x1e35a7bdu * v) >> cache_shift] = v;
                        }
                    }
                }
            };
            while (pos < total) {
                if (pos >= room.end) {
                    // the main image's room: grown, the pixels so far kept
                    if (!_grow(room, pos, pos + 1)) {
                        return _fail(b, err, errc::corrupt, "webp: a VP8L image past its room");
                    }
                    dst = room.dst;
                }
                if ((x & mask) == 0) {
                    g = &group_at(x, y);
                }
                b.fill();
                const uint32_t s = vp8l::read_symbol(t + g->code[0], b, g->mask[0]);
                if (s < 256) {
                    if constexpr (Words) {
                        const uint32_t red = vp8l::read_symbol(t + g->code[1], b, g->mask[1]);
                        b.fill();
                        const uint32_t blue = vp8l::read_symbol(t + g->code[2], b, g->mask[2]);
                        const uint32_t alpha = vp8l::read_symbol(t + g->code[3], b, g->mask[3]);
                        dst[pos++] = alpha << 24 | red << 16 | s << 8 | blue;
                    } else {
                        dst[pos++] = P(s);   // red, blue and alpha take no bits (_green_alone)
                    }
                    if (++x == xsize) {
                        x = 0;
                        ++y;
                        if (b.overrun()) {
                            return _fail(b, err, errc::unexpected_end, "webp: the VP8L data ends before the image");
                        }
                    }
                } else if (s < 256 + 24) {
                    const uint32_t length = _prefix_value(b, s - 256);
                    b.fill();
                    const uint32_t code = vp8l::read_symbol(t + g->code[4], b, g->mask[4]);
                    uint32_t d = _prefix_value(b, code);
                    size_t distance;
                    if (d > 120) {
                        distance = d - 120;
                    } else {
                        const auto& m = vp8l::DistanceMap[d - 1];
                        const int64_t v = int64_t(m[0]) + int64_t(m[1]) * xsize;
                        distance = v < 1 ? 1 : size_t(v);
                    }
                    if (distance > pos || length > total - pos) {
                        return _fail(b, err, errc::corrupt, "webp: a VP8L back reference outside the image");
                    }
                    if (length > room.end - pos) {
                        if (!_grow(room, pos, pos + length)) {
                            return _fail(b, err, errc::corrupt, "webp: a VP8L image past its room");
                        }
                        dst = room.dst;
                    }
                    to_cache(pos);
                    for (uint32_t i = 0; i < length; ++i) {
                        dst[pos + i] = dst[pos + i - distance];
                    }
                    pos += length;
                    x += length;
                    while (x >= xsize) {
                        x -= xsize;
                        ++y;
                    }
                    if (b.overrun()) {
                        return _fail(b, err, errc::unexpected_end, "webp: the VP8L data ends before the image");
                    }
                    if (pos < total) {
                        g = &group_at(x, y);
                    }
                } else {
                    if constexpr (Words) {
                        to_cache(pos);
                        dst[pos++] = cache[s - 280];
                    } else {
                        return _fail(b, err, errc::corrupt, "webp: a VP8L color cache symbol without a cache");
                    }
                    if (++x == xsize) {
                        x = 0;
                        ++y;
                        if (b.overrun()) {
                            return _fail(b, err, errc::unexpected_end, "webp: the VP8L data ends before the image");
                        }
                    }
                }
            }
            if (b.overrun()) {
                return _fail(b, err, errc::unexpected_end, "webp: the VP8L data ends before the image");
            }
            if (room.main && !_out) {
                // an image whose pixels ended within the gathering (its last
                // sixteenth never reached: none, the pixels are all here)
                _grow(room, pos, room.total + 1);
            }
            return true;
        }

        // A length or a distance from its prefix code and extra bits
        template<class Bits>
        SGCL_INLINE_HOT static uint32_t _prefix_value(Bits& b, uint32_t code) noexcept(Bits::Nothrow) {
            if (code < 4) {
                return code + 1;
            }
            const unsigned extra = (code - 2) >> 1;
            const uint32_t offset = (2 + (code & 1)) << extra;
            return offset + b.bits(extra) + 1;
        }

        SGCL_API void _inverse(const Transform& t) noexcept;

        // The predictor transform, row by row in place: the top row from
        // the left, the left column from above, the rest by the block's mode
        SGCL_API void _predict(const Transform& t, uint32_t* p, uint32_t w) noexcept;

        SGCL_API static void _predict_one(unsigned mode, uint32_t* cur, const uint32_t* top, uint32_t x, uint32_t w) noexcept;

        // The color indexing transform: each index (bundled 2, 4 or 8 to a
        // pixel's green when the table is small) replaced by its color, the
        // rows unpacked from the last, right to left, in the same buffer
        SGCL_API void _unpack(const Transform& t, uint32_t* p) noexcept;

        // The color indexing transform of the 8-bit path: each index (bundled
        // as above) replaced by its color's green, in the alpha plane
        SGCL_API void _unpack_alpha(const Transform& t, uint8_t* a) noexcept;

        uint32_t _width = 0;
        uint32_t _height = 0;
        uint64_t _at = 0;
        Transform _transforms[4];
        unsigned _transforms_used = 0;
        std::vector<uint32_t> _pixels;
        std::vector<uint32_t> _stage;   // a large image's first sixteenth, gathered before its room
        uint32_t* _out = nullptr;       // the main image's words: _pixels' or the target's
        Target _target;
        uint8_t* _plane = nullptr;      // decode_alpha's plane
        bool _eight = false;            // the last image went the 8-bit path
        std::vector<uint32_t> _entropy;
        std::vector<uint8_t> _used;
        std::vector<uint32_t> _single;   // the table of a code of one symbol, by the symbol (_codes)
        std::vector<uint32_t> _tables;
        std::vector<Group> _groups;
        std::vector<uint32_t> _cache;
    };
}
