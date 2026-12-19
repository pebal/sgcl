//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/os.h>   // SGCL_INLINE_HOT

namespace sgcl::inline v1::io::mixin {
    // file_status<D>: what a stat says about a file, its name, size, type
    // (an io::file_type in the field type), mode, owner and times, as
    // fields of a struct (io::file_info of the disk and of a file system,
    // net::sftp::file_info of a server's): the questions of its type, whose
    // bodies are the same in both. The provider of the static family
    // io::family::file_status (family.h), which the class declares itself.
    // Nothing protected: the members are aggregates, built with braces by
    // the program (`io::file_info{.name = ".", .type =
    // io::file_type::directory}`), which a protected constructor or
    // destructor of a base would refuse; the program's designated
    // initializers name the fields as before.
    template<class D>
    class file_status {
    public:
        SGCL_INLINE_HOT bool is_regular() const noexcept {
            return _self().type == decltype(D::type)::regular;
        }

        SGCL_INLINE_HOT bool is_directory() const noexcept {
            return _self().type == decltype(D::type)::directory;
        }

        SGCL_INLINE_HOT bool is_symlink() const noexcept {
            return _self().type == decltype(D::type)::symlink;
        }

    private:
        // file_type is fs.h's, which includes this header: the
        // enumerators are named through the field's type, looked up
        // where a body is used
        SGCL_INLINE_HOT const D& _self() const noexcept {
            return static_cast<const D&>(*this);
        }
    };
}
