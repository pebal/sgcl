//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// SMTP TLS Reporting (RFC 8460) in sgcl::net::tls_rpt: the record of where
// a domain's reports go, the report both ways (JSON, its gzip, its mail
// form), a recorder of a sender's sessions, the sending of a report and
// a handler that receives them over HTTPS
// IWYU pragma: begin_exports (the module's umbrella: every header it includes is its API)
#include <sgcl/net/tls_rpt/report.h>
#include <sgcl/net/tls_rpt/send.h>
// IWYU pragma: end_exports
