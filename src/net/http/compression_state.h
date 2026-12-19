//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): the state of the types of
// sgcl/net/http/compression.h, which the programs see declared only (DESIGN 571
// point 2; tools/move_bodies.py, HIDDEN)
#include <sgcl/compress/brotli.h>
#include <sgcl/compress/level.h>
#include <sgcl/compress/zstd.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/api.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/family.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/io/error.h>
#include <sgcl/io/family.h>
#include <sgcl/io/writer.h>
#include <src/net/detail/write_part.h>
#include <src/net/http/detail/chunks.h>

#include <sgcl/net/http/compression.h>
#include <src/net/http/response_writer_state.h>
#include <string>
#include <string_view>

#include <cstddef>
#include <utility>

namespace sgcl::inline v1::net::http {
    namespace detail {
        // Accept-Encoding read: the coding of `ours` (the server's order)
        // the client takes with q above 0 — named, or under "*" — or "" for
        // none (identity). A field that is not there takes identity alone
        // (RFC 9110 §12.5.3: no Accept-Encoding, any coding may be sent, but
        // a server compresses only for a client that asks)
        SGCL_API std::string_view choose_coding(std::string_view accept, const vector<string>& ours) noexcept;

        // Whether a media type is in the list: a prefix ending in '/'
        // ("text/") or a type, compared without its parameters and case
        SGCL_API bool compressible_type(std::string_view content_type, const vector<string>& types) noexcept;

        // Where an encoder writes: during a transform straight into the
        // body (`target`, set for the call alone); anything written outside
        // one (an encoder's header at its making) kept in `bytes` until the
        // next transform puts it first
        struct EncodedBytes {
        public:
            using families = sgcl::families<io::family::writer>;

            BodyBuffer* target = nullptr;
            std::string bytes;   // plain: one response's compressed bytes before the response's body buffer is set (target) (DESIGN 886)

            SGCL_API expected<size_t, io::error> write(span<const byte> in);
        };

        // A body's coding as it goes (WriterImpl::filter): the buffered
        // bytes fed to the encoder at each flush (a sync flush, so that the
        // client decodes them at once) and at the end (the stream closed)
        template<class Encoder, class Options>
        struct EncodingFilter final : BodyFilter {
            tracked_ptr<EncodedBytes> out;
            Encoder encoder;

            explicit EncodingFilter(const Options& o)
            : out(make_tracked<EncodedBytes>()), encoder(io::writer(out), o) {
            }

            // The body's bytes taken out, coded, and the coded bytes written
            // by the encoder straight into the body's blocks: no string
            // between, nothing kept by the filter
            void transform(BodyBuffer& body, bool last) override {
                BodyBuffer plain = std::move(body);
                body.clear();
                if (!out->bytes.empty()) {
                    body.append(out->bytes.data(), out->bytes.size());
                    std::string().swap(out->bytes);
                }
                out->target = &body;
                plain.each([&](const net::detail::WritePart& part) {
                    (void)encoder.write(span<const byte>(part));   // the writer family's sync write takes a span (DESIGN 833)
                });
                plain.release();
                if (last) {
                    (void)encoder.close();
                } else {
                    (void)encoder.flush();
                }
                out->target = nullptr;
            }
        };

        // The decision as the head is made: Vary for every response that
        // could have been compressed; the filter installed for one that is
        SGCL_API void compress_at_head(const CompressionState& st, std::string_view coding, WriterImpl& w);
    }
}

namespace sgcl::inline v1::net::http {
    namespace detail {
        struct CompressionState {
            vector<string> encodings;
            compress::level gzip_level;
            compress::brotli::level brotli_level = 4;
            compress::zstd::level zstd_level = 3;
            size_t min_size = 1024;
            vector<string> types;
        };
    }
}
