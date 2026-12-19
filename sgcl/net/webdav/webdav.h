//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// WebDAV both ways (RFC 4918): a server of a directory as an HTTP handler,
// a client of a server's tree (net::webdav)
// IWYU pragma: begin_exports (the module's umbrella: every header it includes is its API)
#include <sgcl/net/webdav/client.h>
#include <sgcl/net/webdav/server.h>
#include <sgcl/net/webdav/types.h>
// IWYU pragma: end_exports
