//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/io/error.h>
#include <sgcl/io/path.h>
#include <sgcl/io/reader.h>

#include <cstdint>
#include <initializer_list>

// A multipart/form-data body to send (RFC 7578, RFC 2046 §5.1): fields and
// files in their order, a boundary drawn at random, each file read from
// disk as the body is sent, never whole in memory.
//
//   web.post(url, net::http::form{{"name", "value"}, net::http::form::file("upload", "a.png")});
namespace sgcl::inline v1::net::http {
    namespace detail {
        using namespace sgcl::detail;

        // One part: a field's text, or a file by its path
        struct FormPart {
            string name;
            string value;          // a field's text
            string path;           // a file's path; empty for a field
            string filename;       // the name the file goes by in the body
            string content_type;   // a file's type
        };

        struct FormState;   // src/net/http/form_state.h (the library's alone)

        // The body's length and its stream, the files' sizes taken now; the
        // error of a file that cannot be read (a directory is EISDIR)
        SGCL_API expected<pair<io::reader, uint64_t>, io::error> form_body(const tracked_ptr<FormState>& form) noexcept;

        struct FormAccess;
    }

    // A multipart/form-data body (RFC 7578): fields and files in their
    // order, sent by client::post(url, form) or request::set_body(form).
    // A handle of one word, as a request is: a copy is the same form. Its
    // boundary is drawn at random when it is made; a file is read from its
    // path when the body is sent, and its size taken then, for the
    // Content-Length.
    class form {
    public:
        // One part: a field of a name and a text ({"name", "value"}), or a
        // file (form::file)
        class part {
        public:
            SGCL_INLINE_HOT part(const string& name, const string& value) noexcept {
                _p.name = name;
                _p.value = value;
            }

        private:
            friend class form;

            part() noexcept = default;

            detail::FormPart _p;
        };

        // The file at path, sent as the field name: its name in the body
        // the path's last element, its type by its extension
        // (application/octet-stream for one not known) or as given
        SGCL_API static part file(const string& name, const string& path) noexcept;

        SGCL_INLINE_HOT static part file(const string& name, const string& path, const string& content_type) noexcept {
            part p;
            p._p.name = name;
            p._p.path = path;
            p._p.filename = io::path::base(path);
            p._p.content_type = content_type;
            return p;
        }

        // No part yet
        SGCL_API form() noexcept;

        SGCL_API form(std::initializer_list<part> parts) noexcept;

        // A field after the others
        SGCL_API form& add(const string& name, const string& value) noexcept;

        // A part after the others: a field, or a file (form::file)
        SGCL_API form& add(const part& p) noexcept;

        SGCL_API string boundary() const noexcept;

        // "multipart/form-data; boundary=...", the request's Content-Type
        SGCL_API string content_type() const noexcept;

        // The body's length: the files' sizes taken now; the error of a
        // file that cannot be read
        SGCL_INLINE_HOT expected<uint64_t, io::error> content_length() const noexcept {
            auto b = detail::form_body(_s);
            if (!b) {
                return unexpected(b.error());
            }
            return b->second;
        }

        // The body as a stream, its files' sizes taken now (the bytes a
        // client sends), or the error of a file that cannot be read
        SGCL_INLINE_HOT expected<io::reader, io::error> reader() const noexcept {
            auto b = detail::form_body(_s);
            if (!b) {
                return unexpected(b.error());
            }
            return b->first;
        }

    private:
        friend struct detail::FormAccess;

        tracked_ptr<detail::FormState> _s;
    };

    namespace detail {
        struct FormAccess {
            SGCL_INLINE_HOT static const tracked_ptr<FormState>& state(const form& f) noexcept {
                return f._s;
            }
        };
    }
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::net::http::form) == 8);
    static_assert(alignof(sgcl::net::http::form) == 8);
    static_assert(sizeof(sgcl::net::http::form::part) == 40);
    static_assert(alignof(sgcl::net::http::form::part) == 8);
}
#endif
// ABI layout end
