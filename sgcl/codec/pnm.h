//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/codec/error.h>
#include <sgcl/codec/family.h>
#include <sgcl/codec/image.h>
#include <sgcl/codec/options.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/family.h>
#include <sgcl/core/vector.h>
#include <sgcl/io/writer.h>

#include <cstdint>

namespace sgcl::inline v1::codec {
    namespace detail {
        // pnm::kind and pnm::options, outside the class (a nested struct with
        // member initializers cannot be a default argument inside its class)
        enum class PnmKind : uint8_t {
            automatic,   // PGM for gray, PPM for color, PAM for an image with alpha, PFM for a float image
            pbm,         // P1/P4: black and white, a pixel black where its luma is below half
            pgm,         // P2/P5: gray
            ppm,         // P3/P6: RGB
            pam,         // P7: the image's own channels, gray or RGB, with or without alpha
            pfm          // PF/Pf: floats, linear light, RGB or gray (Pf for an image of a gray format), no alpha
        };

        struct PnmOptions {
            PnmKind kind = PnmKind::automatic;
            bool plain = false;   // the ASCII forms P1, P2 and P3 (PAM and PFM have none: errc::invalid_argument)
        };
    }

    // Netpbm: PBM, PGM, PPM (P1 to P6, plain and raw), PAM (P7) and PFM
    // (PF, Pf). decode gives gray8 for PBM (1 black), gray, gray with alpha,
    // RGB or RGBA at 8 bits for a maxval up to 255 and 16 above, the samples
    // scaled to the full range where maxval is neither 255 nor 65535, and
    // rgb_f32 for PFM. encode writes the kind the options ask, PGM for gray,
    // PPM for color, PAM for an image with alpha and PFM for a float image
    // by default, raw unless plain; a float image in another kind as 16
    // bits, sRGB-encoded.
    class pnm {
    public:
        using families = sgcl::families<family::image_format>;

        using kind = detail::PnmKind;
        using options = detail::PnmOptions;

        SGCL_API static expected<image, error> decode(span<const byte> data, const decode_options& o = {}) noexcept;

        SGCL_API static expected<image, error> decode(const io::reader& in, const decode_options& o = {});

        // The file as bytes: errc::invalid_argument for PAM or PFM asked
        // plain or a kind outside the list
        SGCL_API static expected<vector<byte>, error> encode(const image& im, const options& o = {}) noexcept;

        SGCL_API static expected<void, error> encode(const image& im, const io::writer& out, const options& o = {});
    };
}
