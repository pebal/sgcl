//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// S3 in sgcl::net::s3: a client of Amazon S3's REST API and of what speaks
// it, and a server of it on one node; the requests signed and checked by
// AWS Signature Version 4 (net::sigv4)
// IWYU pragma: begin_exports (the module's umbrella: every header it includes is its API)
#include <sgcl/net/s3/types.h>
#include <sgcl/net/s3/client.h>
#include <sgcl/net/s3/server.h>
// IWYU pragma: end_exports
