//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// IMAP of the net module (RFC 9051, IMAP4rev2, with IMAP4rev1's peers):
// net::imap::client, net::imap::server over a backend (memory_backend,
// maildir_backend, or a program's own), the values of the protocol
// (sequence_set, message, envelope, body_structure, criteria ...); the
// parsers under them are in detail/.
// IWYU pragma: begin_exports (the module's umbrella: every header it includes is its API)
#include <sgcl/net/imap/backend.h>
#include <sgcl/net/imap/client.h>
#include <sgcl/net/imap/criteria.h>
#include <sgcl/net/imap/error.h>
#include <sgcl/net/imap/maildir.h>
#include <sgcl/net/imap/server.h>
#include <sgcl/net/imap/types.h>
// IWYU pragma: end_exports
