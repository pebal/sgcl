//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): the state of the types of
// sgcl/net/s3/client.h, which the programs see declared only (DESIGN 571
// point 2; tools/move_bodies.py, HIDDEN)
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/api.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/io/reader.h>
#include <sgcl/net/http/client.h>
#include <sgcl/net/http/response.h>
#include <sgcl/net/s3/types.h>
#include <sgcl/net/sigv4.h>
#include <sgcl/net/s3/client.h>
#include <src/crypto/detail/key_gate.h>

#include <src/net/s3/types_state.h>
#include <atomic>

#include <cstddef>
#include <cstdint>
#include <string>

namespace sgcl::inline v1::net::s3 {
    namespace detail {
        struct ClientState {
            string scheme;
            string host;              // with its port
            string base;              // the endpoint's path, without a "/" at its end
            sigv4::credentials creds;   // the secret and the token read under a use of gate
            string region;
            bool path_style = true;
            // rules-lint: ok no secret: http's credentials are reset when the client is made; cfg holds them, closed by close()
            // (close_settings; NetCloseSecrets_Tests.S3ClientCloseLetsTheHttpCredentialsGo)
            net::http::client http;
            // http's settings, taken once when the client is made and shared
            // by its requests (send_with); http above keeps no credentials
            // (its pool alone serves). close() closes them: http's
            // credentials zeroed, the pool's spaces answered with them
            // dropped (close_settings; RULES 3.17, package 1340)
            tracked_ptr<net::http::detail::ClientSettings> cfg;
            int retries = 3;
            checksum sum = checksum::crc32;
            // The uses of the credentials, published per thread (each one a
            // request's synchronous signature, or a presigned URL's);
            // close() ends the client's work (DESIGN 1101)
            crypto::detail::ThreadGate gate;

            // The secret and the session token zeroed and given back: by
            // close() or the last use after it, when no use reads them
            void wipe() noexcept {
                creds.secret_key.clear();
                creds.session_token.clear();
            }
        };

        // A test's hook of upload (co_upload): run once the file is open,
        // with its path, before the stat. A test removes the file there, so
        // that the stat fails with the file open, to count its descriptor
        // after (DESIGN 1082 J): null in a program; one relaxed load an upload
        SGCL_API extern constinit std::atomic<void (*)(const char*)> upload_opened_test_hook;
    }
}
namespace sgcl::inline v1::net::s3 {
    namespace detail {
        struct ObjectState {
            object_info info;
            net::http::response res;
            io::reader body;          // the response's, or a reader checking its checksum at the end
            bool checked = false;     // body checks the checksum
            optional<pair<uint64_t, uint64_t>> range;
            uint64_t total = 0;

            explicit ObjectState(const net::http::response& r) noexcept
            : res(r), body(r.body()) {
            }
        };
    }
}
namespace sgcl::inline v1::net::s3 {
    namespace detail {
        struct MemoryReaderState {
            vector<byte> data;
            size_t at = 0;
        };
    }
}
namespace sgcl::inline v1::net::s3 {
    namespace detail {
        struct SummingState {
            io::reader in;
            Checksummer sum;
            // plain: the checksum a verifying reader expects, one digest (DESIGN 886)
            std::string want;         // a verifying reader's: the raw checksum the end must give
            bool verify = false;
            bool ended = false;
        };
    }
}
