//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The definitions of sgcl/slog/handler.h the library keeps: the table of an
// empty handler, one per process (DESIGN 580)
#include <sgcl/io/detail/bind.h>
#include <sgcl/slog/handler.h>
#include <sgcl/slog/level.h>
#include <sgcl/slog/record.h>

namespace sgcl::inline v1::slog::detail {
    namespace {
        // the message of every empty value (DESIGN 781)
        [[noreturn]] void no_handler() {
            io::detail::used_empty_value("slog::handler");
        }
    }

    constinit const HandlerTable EmptyHandlerTable{
        [](void*, const record&) {
            no_handler();
        },
        [](void*, slog::level) -> bool {
            no_handler();
        }};
}
