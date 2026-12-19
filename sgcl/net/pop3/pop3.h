//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// POP3 in sgcl::net::pop3: a client (STLS, pop3s, AUTH PLAIN, APOP, UIDL,
// TOP, PIPELINING) and a server of the INBOX of an imap::backend
// IWYU pragma: begin_exports (the module's umbrella: every header it includes is its API)
#include <sgcl/net/pop3/error.h>
#include <sgcl/net/pop3/types.h>
#include <sgcl/net/pop3/client.h>
#include <sgcl/net/pop3/server.h>
// IWYU pragma: end_exports
