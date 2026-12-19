//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// SNMP (namespace sgcl::net::snmp): SNMPv3 in full — a manager's client
// (get, getnext, getbulk, walk, set), an agent of the program's values, the
// User-based Security Model (RFC 3414; HMAC-SHA-1 and HMAC-SHA-2 of RFC
// 7860, AES of RFC 3826 and its 192- and 256-bit forms), engine discovery,
// notifications sent and received (traps and informs); SNMPv2c's reading
// client and its notifications received. No SNMPv1, no SET over v2c.
#pragma once

// IWYU pragma: begin_exports (the module's umbrella: every header it includes is its API)
#include <sgcl/net/snmp/agent.h>
#include <sgcl/net/snmp/client.h>
#include <sgcl/net/snmp/error.h>
#include <sgcl/net/snmp/notification.h>
#include <sgcl/net/snmp/value.h>
// IWYU pragma: end_exports
