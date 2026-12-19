//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/string.h>
#include <sgcl/encoding/error.h>
#include <sgcl/encoding/json.h>
#include <sgcl/io/error.h>

// Problem details for HTTP APIs (RFC 9457): what an API answers an error
// with, as application/problem+json (or application/problem+xml, Appendix
// B), written by response_writer::problem and read back by problem::parse.
namespace sgcl::inline v1::net::http {
    // A problem detail. Its members as RFC 9457 §3.1 names them; a member
    // left empty is not written, but for type ("about:blank" when empty)
    // and, for about:blank, title (the status's reason phrase when empty)
    //
    //     w.problem(404);
    //     w.problem(403, {.type = "https://example.com/probs/out-of-credit", .title = "You do not have enough credit.",
    //                     .detail = "Your current balance is 30, but that costs 50."});
    struct problem {
        string type = "about:blank";
        string title;
        string detail;
        string instance;
        encoding::json extensions;   // further members: an object's (others ignored), e.g. "errors"; a standard member's name among them is left out
        int status = 0;              // the status the body says: response_writer::problem's, problem::from's, parse's

        // From a binding error (request::json/form/query's io::error): 422
        // for a value the type refuses (a mismatched type, a missing or
        // unknown field, a value out of range or refused), 400 for a body
        // that is not JSON or a form at all, 413 for one past its limit, 400
        // for any other error; the error's field as "errors": [{"pointer":
        // "#/age", "detail": "…"}] (RFC 9457 §3's example), the pointer a
        // JSON Pointer of the field as a URI fragment
        SGCL_API static problem from(const io::error& binding_error);

        // A problem from its JSON text (RFC 9457 §3): a member of the wrong
        // type ignored, as the RFC says (§3.1), the members it does not
        // name into extensions; not a JSON object: the error
        SGCL_API static expected<problem, encoding::error> parse(string_view text) noexcept;

        // The text of the problem with this status (0: the problem's own),
        // as application/problem+json; as application/problem+xml (RFC 9457
        // Appendix B: extensions as elements, an array's elements as <i>,
        // a member whose name is no ASCII NCName left out)
        SGCL_API string to_json(int status = 0) const;

        SGCL_API string to_xml(int status = 0) const;
    };
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::net::http::problem) == 64);
    static_assert(alignof(sgcl::net::http::problem) == 8);
}
#endif
// ABI layout end
