//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of src/crypto/detail/argon2.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/async/parallel.h>
#include <sgcl/crypto/detail/blake2.h>
#include <sgcl/crypto/detail/bytes.h>
#include <sgcl/crypto/detail/paths.h>
#include <sgcl/crypto/secure_zero.h>
#include <src/crypto/detail/argon2.h>

#include <cstddef>
#include <cstdint>
#include <cstring>

namespace sgcl::inline v1::crypto::detail {
    void argon2_hash_long(unsigned char* out, uint32_t t, const unsigned char* in, size_t n,
                                 const unsigned char* in2, size_t n2) noexcept {
        unsigned char tl[4];
        store_le32(tl, t);
        Blake2State<Blake2bTraits> h;
        if (t <= 64) {
            h.init(t, nullptr, 0, nullptr, 0, nullptr, 0);
            h.update(tl, 4);
            h.update(in, n);
            h.update(in2, n2);
            h.finish(out);
            secure_zero_object(h);
            return;
        }
        // r = ceil(T / 32) - 2 hashes of 64 bytes, the first 32 bytes of each
        // out, then the last T - 32 r bytes
        uint32_t r = (t + 31) / 32 - 2;
        unsigned char v[64];
        h.init(64, nullptr, 0, nullptr, 0, nullptr, 0);
        h.update(tl, 4);
        h.update(in, n);
        h.update(in2, n2);
        h.finish(v);
        std::memcpy(out, v, 32);
        for (uint32_t i = 1; i < r; ++i) {
            h.init(64, nullptr, 0, nullptr, 0, nullptr, 0);
            h.update(v, 64);
            h.finish(v);
            std::memcpy(out + 32 * i, v, 32);
        }
        uint32_t last = t - 32 * r;
        h.init(last, nullptr, 0, nullptr, 0, nullptr, 0);
        h.update(v, 64);
        h.finish(out + 32 * r);
        secure_zero(v, sizeof v);
        secure_zero_object(h);
    }

    void Argon2Run::run(unsigned char* tag, uint32_t tag_size) noexcept {
        _tag_size = tag_size;
        _first_blocks();
        const bool parallel = _p.lanes > 1 && _segment >= 64;
        for (uint32_t pass = 0; pass < _p.passes; ++pass) {
            for (uint32_t slice = 0; slice < argon2_sync_points; ++slice) {
                if (parallel) {
                    async::parallel_for(_p.lanes, [&](uint32_t lane) noexcept { _segment_fill(pass, lane, slice); },
                                        {.lanes = _p.lanes, .grain = 1});
                } else {
                    for (uint32_t lane = 0; lane < _p.lanes; ++lane) {
                        _segment_fill(pass, lane, slice);
                    }
                }
            }
        }
        // the final block: the lanes' last blocks XORed, through H'
        Argon2Block c = _block(0, _q - 1);
        for (uint32_t lane = 1; lane < _p.lanes; ++lane) {
            const Argon2Block& b = _block(lane, _q - 1);
            for (size_t i = 0; i < argon2_block_words; ++i) {
                c.v[i] ^= b.v[i];
            }
        }
        unsigned char bytes_c[1024];
        for (size_t i = 0; i < argon2_block_words; ++i) {
            store_le64(bytes_c + 8 * i, c.v[i]);
        }
        argon2_hash_long(tag, tag_size, bytes_c, sizeof bytes_c);
        secure_zero(bytes_c, sizeof bytes_c);
        secure_zero_object(c);
    }

    void Argon2Run::_first_blocks() noexcept {
        unsigned char h0[72];
        Blake2State<Blake2bTraits> h;
        h.init(64, nullptr, 0, nullptr, 0, nullptr, 0);
        auto le = [&](uint32_t x) {
            unsigned char b[4];
            store_le32(b, x);
            h.update(b, 4);
        };
        le(_p.lanes);
        le(_tag_size);
        le(_p.memory);
        le(_p.passes);
        le(argon2_version);
        le(_p.variant);
        le(uint32_t(_p.password_size));
        h.update(_p.password, _p.password_size);
        le(uint32_t(_p.salt_size));
        h.update(_p.salt, _p.salt_size);
        le(uint32_t(_p.secret_size));
        h.update(_p.secret, _p.secret_size);
        le(uint32_t(_p.ad_size));
        h.update(_p.ad, _p.ad_size);
        h.finish(h0);
        secure_zero_object(h);
        unsigned char block[1024];
        for (uint32_t lane = 0; lane < _p.lanes; ++lane) {
            for (uint32_t j = 0; j < 2; ++j) {
                store_le32(h0 + 64, j);
                store_le32(h0 + 68, lane);
                argon2_hash_long(block, 1024, h0, 72);
                Argon2Block& b = _block(lane, j);
                for (size_t i = 0; i < argon2_block_words; ++i) {
                    b.v[i] = load_le64(block + 8 * i);
                }
            }
        }
        secure_zero(block, sizeof block);
        secure_zero(h0, sizeof h0);
    }

    void Argon2Run::_segment_fill(uint32_t pass, uint32_t lane, uint32_t slice) noexcept {
        const bool independent = _p.variant == 1 || (_p.variant == 2 && pass == 0 && slice < 2);
        Argon2Block address, input, zero;
        if (independent) {
            std::memset(&zero, 0, sizeof zero);
            std::memset(&input, 0, sizeof input);
            input.v[0] = pass;
            input.v[1] = lane;
            input.v[2] = slice;
            input.v[3] = uint64_t(_q) * _p.lanes;
            input.v[4] = _p.passes;
            input.v[5] = _p.variant;
        }
        auto next_addresses = [&] {
            ++input.v[6];
            Argon2Block t;
            argon2_g(t, zero, input, false);
            argon2_g(address, zero, t, false);
        };
        uint32_t start = 0;
        if (pass == 0 && slice == 0) {
            start = 2;   // the first two blocks of a lane are H0's
            if (independent) {
                next_addresses();
            }
        }
        uint32_t column = slice * _segment + start;
        uint32_t prev = column == 0 ? _q - 1 : column - 1;
        // One block; the segment's last through G's wiping form, so that
        // the state of the last block a thread computes (the final blocks
        // give the tag) leaves its stack once per segment, never per block
        auto fill = [&]<bool Wipe>(uint32_t index, uint32_t column, uint32_t prev) SGCL_CRYPTO_LAMBDA_INLINE {
            uint64_t rand;
            if (independent) {
                if (index % argon2_block_words == 0) {
                    next_addresses();
                }
                rand = address.v[index % argon2_block_words];
            } else {
                rand = _block(lane, prev).v[0];
            }
            // §3.4.1.2: the lane, then the block within the reference area
            uint32_t ref_lane = uint32_t((rand >> 32) % _p.lanes);
            if (pass == 0 && slice == 0) {
                ref_lane = lane;
            }
            const bool same = ref_lane == lane;
            uint64_t area;
            if (pass == 0) {
                area = same ? uint64_t(slice) * _segment + index - 1 : uint64_t(slice) * _segment - (index == 0 ? 1 : 0);
            } else {
                area = same ? uint64_t(_q) - _segment + index - 1 : uint64_t(_q) - _segment - (index == 0 ? 1 : 0);
            }
            uint64_t j1 = uint32_t(rand);
            uint64_t x = (j1 * j1) >> 32;
            uint64_t y = (area * x) >> 32;
            uint64_t relative = area - 1 - y;
            uint64_t first = pass != 0 && slice != argon2_sync_points - 1 ? uint64_t(slice + 1) * _segment : 0;
            uint32_t ref = uint32_t((first + relative) % _q);
            argon2_g<Wipe>(_block(lane, column), _block(lane, prev), _block(ref_lane, ref), pass != 0);
        };
        uint32_t index = start;
        for (; index + 1 < _segment; ++index, ++column, prev = column - 1) {
            fill.template operator()<false>(index, column, prev);
        }
        if (index < _segment) {
            fill.template operator()<true>(index, column, prev);
        }
        if (independent) {
            secure_zero_object(address);
            secure_zero_object(input);
        }
    }
}
