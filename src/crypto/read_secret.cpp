//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/crypto/read_secret.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/aliases.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/string.h>
#include <sgcl/crypto/read_secret.h>
#include <sgcl/crypto/secret.h>
#include <sgcl/io/error.h>
#include <sgcl/io/file.h>
#include <sgcl/io/terminal.h>
#include <sgcl/core/detail/park.h>
#include <src/core/detail/os.h>   // os::io_count: a call's most bytes (DESIGN 840)

#include <cerrno>
#include <cstddef>
#include <fcntl.h>
#include <string_view>
#include <unistd.h>
#include <utility>

namespace sgcl::inline v1::crypto {
    expected<secret_bytes, io::error> read_secret(string_view path) {
        auto f = io::open(string(path));   // the file keeps its path while it is open: one string a call, beside the system's open
        if (!f) {
            return unexpected(f.error());
        }
        secret_bytes out(secret_bytes::inline_capacity);
        size_t n = 0;
        // a read that throws (a wait on the reactor whose start is refused,
        // std::system_error) closes the file before the throw goes on, as
        // every other way out (RULES 3.13; DESIGN 1151); the bytes read so
        // far are out's, zeroed by its destructor as the throw leaves
        try {
            for (;;) {
                if (n == out.size()) {
                    out.resize(out.size() * 2);
                }
                auto r = f->read(out.as_span().subspan(n));
                if (!r) {
                    (void)f->close();   // now, as after a whole read, not when the collector finds the file dead
                    return unexpected(r.error());
                }
                if (*r == 0) {
                    break;
                }
                n += *r;
            }
        } catch (...) {
            (void)f->close();
            throw;
        }
        out.resize(n);
        (void)f->close();
        return out;
    }

    namespace detail {
        void terminal_put(int fd, std::string_view text) noexcept {
            while (!text.empty()) {
                ssize_t n;
                sgcl::detail::parked([&] { n = ::write(fd, text.data(), sgcl::detail::os::io_count(text.size())); });   // a terminal may hold its output: parked (DESIGN 598)
                if (n < 0) {
                    if (errno == EINTR) {
                        continue;
                    }
                    return;
                }
                text.remove_prefix(size_t(n));
            }
        }
    }

    expected<secret_text, io::error> read_password(string_view prompt) {
        int fd;
        do {
            fd = ::open("/dev/tty", O_RDWR | O_NOCTTY | O_CLOEXEC);
        } while (fd < 0 && errno == EINTR);
        if (fd < 0) {
            return unexpected(io::last_error("read_password", "/dev/tty"));
        }
        detail::terminal_put(fd, prompt);
        auto quiet = io::disable_echo(fd);
        if (!quiet) {
            ::close(fd);
            return unexpected(io::error(quiet.error().code(), "read_password", "/dev/tty"));
        }
        secret_bytes out(secret_bytes::inline_capacity);
        size_t kept = 0;     // the password's bytes, at the front
        bool line = false;   // its end read
        optional<io::error> failed;
        while (!line) {
            if (kept == out.size()) {
                out.resize(out.size() * 2);   // the old block zeroed
            }
            byte* const at = out.as_span().data() + kept;   // taken before the park: the call below it makes and holds nothing managed (park.h)
            const size_t room = out.size() - kept;
            ssize_t n;
            sgcl::detail::parked([&] { n = ::read(fd, at, sgcl::detail::os::io_count(room)); });   // waits for the typing: parked (DESIGN 598)
            if (n < 0) {
                if (errno == EINTR) {
                    continue;
                }
                failed = io::last_error("read_password", "/dev/tty");
                break;
            }
            if (n == 0) {
                if (kept == 0) {
                    failed = io::error(io::errc::unexpected_eof, "read_password", "/dev/tty");
                }
                break;
            }
            // the bytes read, edited in place: a backspace takes one back, the
            // line ends at its "\n"
            byte* b = out.as_span().data();
            const size_t end = kept + size_t(n);
            for (size_t i = kept; i < end; ++i) {
                const unsigned char c = (unsigned char)b[i];
                b[i] = byte(0);
                if (c == '\n') {
                    line = true;
                    break;
                }
                if (c == '\b' || c == 0x7F) {
                    if (kept > 0) {
                        b[--kept] = byte(0);
                    }
                    continue;
                }
                b[kept++] = byte(c);
            }
        }
        (void)quiet->restore();
        detail::terminal_put(fd, "\n");
        ::close(fd);
        if (kept > 0 && (unsigned char)out.as_span()[kept - 1] == '\r') {
            --kept;
        }
        out.resize(kept);   // a shrink zeroes the bytes it drops
        if (failed) {
            return unexpected(*failed);
        }
        return secret_text(std::move(out));   // the bytes taken over, no copy
    }
}
