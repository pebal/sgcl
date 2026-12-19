//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// HTTP of the net module, 1.1 and 2, over TCP or TLS (https://):
// net::http::client with its pool, net::http::server with its routes,
// the messages (request, response, response_writer), headers, status,
// cookie, cookie_jar with the public suffix list, download (continued
// with Range and If-Range), files and content answered with validators,
// conditional requests and ranges (serve.h), the client's proxy, multipart/form-data (form, multipart_reader), WebSocket,
// Server-Sent Events, the middlewares (middleware.h: cors, recovery,
// request_log, body_limit, rate_limit; session.h: sessions; csrf.h; auth.h: basic_auth,
// digest_auth, which the client answers; compression.h: the responses
// compressed, which the client decodes), the client's cache (cache.h), a reverse proxy (reverse_proxy) and a forward one (forward_proxy), the test utilities
// (test_server, response_recorder, test_request); the parsers under
// them are in detail/.
// IWYU pragma: begin_exports (the module's umbrella: every header it includes is its API)
#include <sgcl/net/http/assets.h>
#include <sgcl/net/http/auth.h>
#include <sgcl/net/http/bind.h>
#include <sgcl/net/http/cache.h>
#include <sgcl/net/http/download.h>
#include <sgcl/net/http/events.h>
#include <sgcl/net/http/client.h>
#include <sgcl/net/http/compression.h>
#include <sgcl/net/http/cookie.h>
#include <sgcl/net/http/cookie_jar.h>
#include <sgcl/net/http/csp.h>
#include <sgcl/net/http/csrf.h>
#include <sgcl/net/http/form.h>
#include <sgcl/net/http/forward_proxy.h>
#include <sgcl/net/http/headers.h>
#include <sgcl/net/http/idempotency.h>
#include <sgcl/net/http/live_reload.h>
#include <sgcl/net/http/load_shed.h>
#include <sgcl/net/http/middleware.h>
#include <sgcl/net/http/multipart.h>
#include <sgcl/net/http/problem.h>
#include <sgcl/net/http/proxy.h>
#include <sgcl/net/http/public_suffix.h>
#include <sgcl/net/http/request.h>
#include <sgcl/net/http/response.h>
#include <sgcl/net/http/response_writer.h>
#include <sgcl/net/http/reverse_proxy.h>
#include <sgcl/net/http/server.h>
#include <sgcl/net/http/serve.h>
#include <sgcl/net/http/session.h>
#include <sgcl/net/http/status.h>
#include <sgcl/net/http/test.h>
#include <sgcl/net/http/uploads.h>
#include <sgcl/net/http/webhook.h>
#include <sgcl/net/http/websocket.h>
// IWYU pragma: end_exports
