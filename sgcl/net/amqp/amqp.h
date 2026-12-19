//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// AMQP 0-9-1, RabbitMQ's protocol: a client of a broker's exchanges and
// queues (net::amqp)
// IWYU pragma: begin_exports (the module's umbrella: every header it includes is its API)
#include <sgcl/net/amqp/client.h>
#include <sgcl/net/amqp/error.h>
#include <sgcl/net/amqp/types.h>
// IWYU pragma: end_exports
