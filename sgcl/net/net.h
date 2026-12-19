//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The net module: addresses (ip_address, ip_network, net::endpoint, ip_set, prefix_map),
// connections (net::connection, net::listener, net::udp::socket), the
// protocols that make them (tcp, udp, unix_domain, socks5 through a
// proxy), names (dns), URLs (url, query_params) and the machine's
// interfaces (interfaces), and a simulated network for tests
// (simulated_network), and the module's families (family.h; the shared
// code of five of them, the providers, under mixin/). TLS 1.3 is sgcl/net/tls.h, HTTP
// sgcl/net/http/http.h.
// IWYU pragma: begin_exports (the module's umbrella: every header it includes is its API)
#include <sgcl/net/connection.h>
#include <sgcl/net/dns.h>
#include <sgcl/net/error.h>
#include <sgcl/net/interface.h>
#include <sgcl/net/ip.h>
#include <sgcl/net/ip_set.h>
#include <sgcl/net/mdns.h>
#include <sgcl/net/family.h>
#include <sgcl/net/simulated_network.h>
#include <sgcl/net/socket.h>
#include <sgcl/net/socks5.h>
#include <sgcl/net/url.h>
// IWYU pragma: end_exports
