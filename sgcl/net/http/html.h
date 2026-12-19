//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/expected.h>
#include <sgcl/net/http/response_writer.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/mapper.h>
#include <sgcl/txt/stencil.h>
#include <sgcl/txt/stencil_set.h>

#include <memory>
#include <type_traits>

// HTML pages as responses: response_writer::html over an html_stencil or a
// set of them (txt), with the request's CSP nonce (csp.h). The functions on
// txt::value are in the library; the one for a value of the program's
// through its view is here.
namespace sgcl::inline v1::net::http {
    template<class T>
        requires(!std::is_convertible_v<const T&, txt::value>)
    expected<void, io::error> response_writer::html(const txt::html_stencil_set& s, string_view name, const T& data,
                                                    const mapper_view<T>& view, int code) {
        return html(s, name, txt::detail::viewed_value(std::addressof(data), sgcl::detail::value_ops<T>(), sgcl::detail::MapperAccess::call(view)), code);
    }
}
