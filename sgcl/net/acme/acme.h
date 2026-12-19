//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// ACME of the net module (RFC 8555): net::acme::client, the protocol from
// the client's side; net::acme::manager, certificates obtained and renewed
// by themselves for a TLS server; net::acme::test_server, a CA on the
// loopback for tests; the account's key, the objects of the protocol, the
// errors of the acme category.
// IWYU pragma: begin_exports (the module's umbrella: every header it includes is its API)
#include <sgcl/net/acme/error.h>
#include <sgcl/net/acme/key.h>
#include <sgcl/net/acme/types.h>
#include <sgcl/net/acme/client.h>
#include <sgcl/net/acme/manager.h>
#include <sgcl/net/acme/test_server.h>
// IWYU pragma: end_exports
