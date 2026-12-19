//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): the state of the types of
// sgcl/net/sigv4.h, which the programs see declared only (DESIGN 571
// point 2; tools/move_bodies.py, HIDDEN)
#include <sgcl/core/aliases.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/function.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>
#include <sgcl/crypto/secret.h>
#include <sgcl/crypto/sha256.h>
#include <sgcl/io/error.h>
#include <sgcl/io/reader.h>

#include <sgcl/net/sigv4.h>
#include <cstdio>
#include <cstdlib>

#include <cstdint>
#include <string>

namespace sgcl::inline v1::net::sigv4 {
    namespace detail {
        // A presigned URL's expiry, 1 s to 7 days, or std::invalid_argument
        // naming the caller (sigv4::presign, s3's presign_get/presign_put)
        void check_expires(duration expires, const char* who);

        struct ChunkedReaderState {
            io::reader in;
            ChunkMode mode = ChunkMode::signed_chunks;
            // The day's signing key, a secret (RULES 3.17): none in the unsigned
            // mode, and reset (its bytes zeroed) when the body ends or fails
            // (done, failed), not left to the sweep
            optional<crypto::secret<32>> key;
            std::string amz;   // plain: the request's date and time, 16 characters (DESIGN 886)
            std::string scope;   // plain: the credential scope, date/region/service/aws4_request (DESIGN 886)
            std::string previous;   // plain: the previous chunk's signature, 64 hex digits (DESIGN 886)
            vector<byte> buf = vector<byte>(16384);   // managed: a read of the source holds it by a slice (DESIGN 827)
            size_t at = 0;            // the first byte not taken
            size_t end = 0;           // past the last byte read
            uint64_t left = 0;        // of the chunk's data still to give
            bool in_chunk = false;
            crypto::sha256 hash;
            // plain: the chunk's signature, 64 hex digits (DESIGN 886)
            std::string signature;    // of the chunk in progress
            bool done = false;
            bool failed = false;
            bool last = false;        // the last chunk taken in a read that gave bytes: its trailers at the next read
            optional<io::error> pending;   // an error met after a read's bytes: the next read's answer
            function<void(const string&, const string&)> on_trailer;
        };
    }
}
namespace sgcl::inline v1::net::sigv4 {
    namespace detail {
        struct ChunkedWriterState {
            io::reader in;
            ChunkMode mode = ChunkMode::signed_chunks;
            // The day's signing key, a secret (RULES 3.17): none in the unsigned
            // mode, and reset (its bytes zeroed) with the final chunk (ended)
            // or at the source's first error (failure), not left to the sweep
            optional<crypto::secret<32>> key;
            std::string amz;   // plain: the request's date and time, 16 characters (DESIGN 886)
            std::string scope;   // plain: the credential scope, date/region/service/aws4_request (DESIGN 886)
            std::string previous;   // plain: the previous chunk's signature, 64 hex digits (DESIGN 886)
            size_t chunk = 64 * 1024;
            vector<byte> data;        // the chunk read; managed: a read of the source holds it by a slice (DESIGN 827)
            // plain: one encoded chunk not yet given, at most chunk (64 KB by default) and its header (DESIGN 886)
            std::string out;          // encoded, not yet given
            size_t at = 0;
            bool ended = false;
            optional<io::error> failure;   // the source's first error: every later read returns it
            function<vector<pair<string, string>>()> trailers;
        };
    }
}
