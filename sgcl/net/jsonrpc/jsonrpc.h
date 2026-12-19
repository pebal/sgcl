//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// JSON-RPC 2.0 both ways: methods served over a stream, a WebSocket or
// HTTP, calls made over the same (net::jsonrpc)
// IWYU pragma: begin_exports (the module's umbrella: every header it includes is its API)
#include <sgcl/net/jsonrpc/client.h>
#include <sgcl/net/jsonrpc/error.h>
#include <sgcl/net/jsonrpc/methods.h>
#include <sgcl/net/jsonrpc/peer.h>
// IWYU pragma: end_exports
