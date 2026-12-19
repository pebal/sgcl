//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The library's polymorphic detail classes that the public headers' inline
// code makes in the program (DESIGN 931): their vtables and typeinfo are the
// library's and must be its exports, or a program of the shared library
// that names the function fails to link. tests_net links the shared library
// in a shared build: this file's link is the test. jsonrpc::peer::connect
// makes an RpcStreamLink over a connection and an RpcWsLink over a WebSocket;
// both forms are named here, their addresses kept where the optimizer cannot
// drop them, so that their bodies, and the vtables they name, are linked
#include <tests/types.h>
#include <sgcl/net/jsonrpc/peer.h>

namespace {
    using ConnectionForm = net::jsonrpc::peer (*)(const net::connection&, const net::jsonrpc::peer::options&);
    using WebSocketForm = net::jsonrpc::peer (*)(const net::http::websocket&, const net::jsonrpc::peer::options&);

    ConnectionForm volatile connection_form = nullptr;
    WebSocketForm volatile websocket_form = nullptr;
}

TEST(NetSharedLinks_Tests, JsonRpcOverAConnectionAndAWebSocketLink) {
    connection_form = &net::jsonrpc::peer::connect;
    websocket_form = &net::jsonrpc::peer::connect;
    EXPECT_NE(connection_form, nullptr);
    EXPECT_NE(websocket_form, nullptr);
}
