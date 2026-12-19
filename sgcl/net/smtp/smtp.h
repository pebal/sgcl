//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// SMTP in sgcl::net::smtp: a client (send in one line, a session for
// several messages, delivery to the recipients' exchangers) and a server
// with a handler per message, on the messages of encoding::email; the
// checks of mail's origin a receiver makes (net::spf, net::dkim,
// net::dmarc, net::arc) and the Authentication-Results field; a sender's
// MTA-STS (net::mta_sts) and TLS reports (net::tls_rpt)
// IWYU pragma: begin_exports (the module's umbrella: every header it includes is its API)
#include <sgcl/net/smtp/authentication_results.h>
#include <sgcl/net/smtp/sender_checks.h>
#include <sgcl/net/smtp/envelope.h>
#include <sgcl/net/smtp/client.h>
#include <sgcl/net/smtp/server.h>
#include <sgcl/net/arc.h>
#include <sgcl/net/mta_sts.h>
#include <sgcl/net/tls_rpt/report.h>
#include <sgcl/net/tls_rpt/send.h>
// IWYU pragma: end_exports
