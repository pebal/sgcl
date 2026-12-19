//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The DNS server of the net module: net::dns::name_server (authoritative
// zones, a caching resolver forwarding or from the root, hooks, a
// blocklist, policy zones; UDP, TCP, TLS and HTTPS), net::dns::zone and
// net::dns::record (master files), net::dns::blocklist, the hooks' facts
// net::dns::query and net::dns::answer.
// IWYU pragma: begin_exports (the module's umbrella: every header it includes is its API)
#include <sgcl/net/dns_server/record.h>
#include <sgcl/net/dns_server/zone.h>
#include <sgcl/net/dns_server/blocklist.h>
#include <sgcl/net/dns_server/query.h>
#include <sgcl/net/dns_server/name_server.h>
// IWYU pragma: end_exports
