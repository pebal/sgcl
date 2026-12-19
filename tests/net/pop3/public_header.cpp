//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// sgcl/net/pop3/server.h declares the server's state and defines none of it
// (the module review of net-mail, D7; RULES §5 "The compiled library":
// sgcl/ holds the public API and what its inline code needs). A unit that
// includes the public header alone, as a program does, sees the settings
// and the server's state as incomplete types; their definitions, with the
// session's, lie in src/net/pop3/detail/session.h. Before, the header
// defined them (and exported the session's entry points)
#include <sgcl/net/pop3/server.h>

#include <gtest/gtest.h>

namespace {
    template<class T>
    concept complete = requires { sizeof(T); };
}

static_assert(!complete<sgcl::net::pop3::detail::Pop3ServerSettings>);
static_assert(!complete<sgcl::net::pop3::detail::Pop3ServerImpl>);

TEST(Pop3PublicHeader, DefinesNoStateOfTheServer) {
    SUCCEED();   // the static_asserts above decide it
}
