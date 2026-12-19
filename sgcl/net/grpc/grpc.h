//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// gRPC of the net module over its HTTP/2 (h2 with TLS, h2c by prior
// knowledge) and gRPC-Web: net::grpc::channel, a client's way to a server,
// with the four kinds of call (unary, and streaming as async channels),
// deadlines sent as grpc-timeout, metadata, gzip; net::grpc::server with
// handlers of the four kinds, a context whose stop token is the call's
// deadline and cancellation, the health and reflection services. The
// messages are encoding::protobuf's types, the stubs written by
// tools/sgcl_protoc.py --grpc.
// IWYU pragma: begin_exports (the module's umbrella: every header it includes is its API)
#include <sgcl/net/grpc/channel.h>
#include <sgcl/net/grpc/error.h>
#include <sgcl/net/grpc/health.h>
#include <sgcl/net/grpc/metadata.h>
#include <sgcl/net/grpc/server.h>
// IWYU pragma: end_exports
