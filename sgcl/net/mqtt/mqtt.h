//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// MQTT (5.0 and 3.1.1) in sgcl::net::mqtt: a client and a broker over TCP,
// TLS and WebSocket
// IWYU pragma: begin_exports (the module's umbrella: every header it includes is its API)
#include <sgcl/net/mqtt/error.h>
#include <sgcl/net/mqtt/types.h>
#include <sgcl/net/mqtt/client.h>
#include <sgcl/net/mqtt/broker.h>
// IWYU pragma: end_exports
