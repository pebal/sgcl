//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The decompression of OpenPGP's compressed data packets (RFC 9580 §5.6):
// crypto is below compress, so compress installs its decoders here when a
// program links them (src/compress/openpgp_hooks.cpp, which
// sgcl/compress/compress.h references), and a program that does not gets
// errc::unsupported for a compressed message.
#pragma once

#include <sgcl/core/detail/api.h>

#include <cstddef>
#include <cstdint>
#include <memory>

namespace sgcl::inline v1::crypto::openpgp::detail {
    // A decoder of one compressed packet's data, fed as it arrives: a
    // stream reads a packet of any size through a window of the decoder's
    // own (DEFLATE's 32 KB of history, a bzip2 block), never the whole of
    // it. Everything it held of the data, compressed or not, is zeroed
    // before its memory goes (a plaintext's). A class with virtual
    // functions: three decoders of another module behind one door, which a
    // table of function pointers would only imitate.
    class Inflater {
    public:
        enum class Status : uint8_t {
            need_input,   // every byte given taken; more is needed
            more,         // more may come of what is held: call again
            done,         // the data ended (bytes after it left in [in, end))
            failed        // not data of the algorithm, or cut short
        };

        virtual ~Inflater() = default;

        // Decodes from [in, end), `in` moved past what it took; the next
        // piece of the data in [out, out + n), valid until the next call
        // (n may be 0). final: no input follows end, so running out of it
        // fails.
        virtual Status decode(const uint8_t*& in, const uint8_t* end, bool final, const uint8_t*& out, size_t& n) noexcept = 0;
    };

    // The decoder of algorithm (1 ZIP: raw DEFLATE, 2 ZLIB, 3 BZip2), or
    // nullptr for another
    using Decompress = std::unique_ptr<Inflater> (*)(uint8_t algorithm);

    SGCL_API void set_decompress(Decompress f) noexcept;

    // The installed one, or nullptr
    Decompress decompress() noexcept;
}
