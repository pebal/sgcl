//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/os.h>   // SGCL_INLINE_HOT

#include <type_traits>
#include <utility>

namespace sgcl::inline v1::net::mixin {
    // The provider of the messages received with a body
    // (net::family::message_body: http::request, http::response, s3::object;
    // MIXINS.md §6): body(), the body as an io::reader, and async_bytes() and
    // async_text(), the body whole for a task, are D's own. What it carries
    // are the forms for a thread, each its async form waited for: the
    // reading runs on the scheduler and the thread waits for it (never from
    // a worker, which would wait for itself). The result is the async form's:
    // expected<vector<byte>, E> and expected<string, E>, E the error of the
    // member's module (io::error, s3::error), computed at the call.
    template<class D>
    class message_body {
    public:
        message_body() = default;

        // The whole body as bytes
        template<class S = D>
        auto bytes() const -> std::remove_cvref_t<decltype(std::declval<const S&>().async_bytes().wait())> {
            return self().async_bytes().wait();
        }

        // The whole body as text
        template<class S = D>
        auto text() const -> std::remove_cvref_t<decltype(std::declval<const S&>().async_text().wait())> {
            return self().async_text().wait();
        }

    protected:
        message_body(const message_body&) = default;
        message_body& operator=(const message_body&) = default;

    private:
        SGCL_INLINE_HOT const D& self() const noexcept {
            return static_cast<const D&>(*this);
        }
    };
}
