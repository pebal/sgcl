//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/hash/crc.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/hash/crc.h>
#include <sgcl/hash/detail/crc_arm64.h>
#include <sgcl/hash/detail/crc_fold.h>
#include <sgcl/hash/detail/crc_x86.h>   // IWYU pragma: keep (needed by x86-64: the macros its #if lines test there)

#include <cstddef>
#include <cstdint>
#include <iterator>
#include <stdexcept>

namespace sgcl::inline v1::hash::detail {
#if defined(SGCL_HASH_ARM64) || defined(SGCL_HASH_X86)
    namespace {
        // The catalogue's models in the frame of crc_fold.h, by index
        struct CatalogueFold {
            CrcFoldConstants k[std::size(crc_catalogue)];
        };

        constexpr CatalogueFold make_catalogue_fold() noexcept {
            CatalogueFold f {};
            for (size_t i = 0; i < std::size(crc_catalogue); ++i) {
                f.k[i] = crc_fold_constants(crc_reflect(crc_catalogue[i].model.poly, crc_catalogue[i].model.width));
            }
            return f;
        }

        constexpr CatalogueFold catalogue_fold = make_catalogue_fold();
    }

    // a model whose bytes go in most significant bit first: its register
    // and its bytes' bits reversed into the reflected frame and back
    uint64_t crc_named_fold(const crc_model& m, uint64_t r, const unsigned char* p, size_t n) noexcept {
        const CrcFoldConstants& k = catalogue_fold.k[m.catalogue];
        if (m.refin) {
            return crc_fold_any(k, r, p, n, false);
        }
        return crc_reflect(crc_fold_any(k, crc_reflect(r, 64), p, n, true), 64);
    }
#endif

    void crc_nibble_table(const crc_model& m, uint64_t* t) noexcept {
        if (m.refin) {
            const uint64_t p = crc_reflect(m.poly, m.width);
            for (unsigned i = 0; i < 16; ++i) {
                uint64_t r = i;
                for (int b = 0; b < 4; ++b) {
                    r = (r >> 1) ^ (p & (uint64_t(0) - (r & 1)));
                }
                t[i] = r;
            }
        } else {
            const uint64_t p = m.poly << (64 - m.width);
            for (unsigned i = 0; i < 16; ++i) {
                uint64_t r = uint64_t(i) << 60;
                for (int b = 0; b < 4; ++b) {
                    r = (r << 1) ^ (p & (uint64_t(0) - (r >> 63)));
                }
                t[i] = r;
            }
        }
    }
}

namespace sgcl::inline v1::hash {
    crc::crc(const crc_model& m)
    : _model(m) {
        const uint64_t mask = detail::crc_mask(m.width);
        if (m.width < 1 || m.width > 64 || (m.poly & ~mask) || (m.init & ~mask) || (m.xorout & ~mask) || !(m.poly & 1)) {
            throw std::invalid_argument("sgcl::hash::crc: a model of width 1..64 whose polynomial (odd), start and final XOR fit the width");
        }
        if (m.catalogue && m.catalogue < std::size(detail::crc_catalogue) && detail::crc_catalogue[m.catalogue].model == m) {
            _named = &detail::crc_catalogue[m.catalogue];
        } else {
            _model.catalogue = 0;
            detail::crc_nibble_table(m, _nibbles);
        }
        reset();
    }
}
