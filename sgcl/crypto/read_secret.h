//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/crypto/secret.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/expected.h>
#include <sgcl/io/error.h>

#include <cstddef>
#include <string_view>

namespace sgcl::inline v1::crypto {
    // A file's bytes as a secret: a private key's PEM, a password, a key
    // file. The bytes go straight from the file into a secret_bytes, never
    // through managed memory (io::read_file gives a managed vector); every
    // block a growth leaves behind is zeroed. The file is read to its end
    // on this thread (a task's form, if one is asked for, would run it on
    // the blocking pool).
    SGCL_API expected<secret_bytes, io::error> read_secret(string_view path);

    namespace detail {
        // The text written to the terminal whole, EINTR retried; nothing
        // done about a failure (a prompt that cannot be shown changes nothing)
        SGCL_API void terminal_put(int fd, std::string_view text) noexcept;
    }

    // A password typed on the process's own terminal (/dev/tty, whatever
    // the standard streams were redirected to): the prompt written to it,
    // the echo turned off (io::disable_echo), a line read straight into
    // the bytes of a secret_text (a typed password is text, DESIGN 761),
    // never through managed memory or a buffer left behind
    // (getpass and Python's getpass read into a string the collector would
    // free without zeroing), the modes given back on every path and the new
    // line the hidden Enter did not show written after it. A backspace (BS
    // or DEL) takes the last byte back; the line's "\n" (and a "\r" before
    // it) is not part of it. ENXIO with the path /dev/tty when the process
    // has no terminal (a service, a job of a scheduler);
    // io::errc::unexpected_eof when the input ends (^D) before anything was
    // typed
    SGCL_API expected<secret_text, io::error> read_password(string_view prompt = {});
}
