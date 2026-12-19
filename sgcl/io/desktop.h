//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/expected.h>
#include <sgcl/io/error.h>
#include <sgcl/io/exec.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/string.h>

#include <cerrno>
#include <ctime>
#include <fcntl.h>
#include <string_view>
#include <sys/stat.h>
#include <unistd.h>

namespace sgcl::inline v1::io {
    // The desktop: a file or a URL opened with the application the user
    // chose for it (macOS's open, xdg-open, ShellExecute; Python's
    // webbrowser, Qt's QDesktopServices), a file shown in the file
    // manager, a file moved to the trash rather than removed for good.

    namespace detail {
        // A URL by RFC 3986's scheme: a letter, then letters, digits, +, -
        // and ., then ':'
        SGCL_API bool has_scheme(std::string_view s) noexcept;

        // A path given to the desktop's command as an argument, never as an
        // option of it: a relative path that starts with '-' ("-R", "--x")
        // with "./" before it, which names the same file (audit io-slog 20)
        SGCL_API string not_an_option(const string& path) noexcept;

        // The desktop's command run to its end: its exit status the
        // error's, its standard error dropped
        SGCL_API expected<void, error> desktop_command(const char* op, const string& target, io::command c) noexcept;
    }

    // A file, a directory or a URL opened with the application the user's
    // desktop has for it, as a double click opens it: `open` on macOS,
    // `xdg-open` on Linux, ShellExecute on Windows. A path that exists is a
    // file; anything else with a scheme (https:, mailto:, file:) a URL;
    // anything else ENOENT. Returns once the desktop has taken it, not when
    // the application ends. A relative path that starts with '-' is given
    // as "./-..." (never an option of open or xdg-open). A URL of any
    // scheme is opened, and a file: URL of an application, a .command or a
    // .terminal file runs a program on macOS: a URL from outside (a link in
    // a document, a message, a request) is checked against the schemes the
    // program means (https, mailto) before it comes here
    SGCL_API expected<void, error> launch(string_view path_or_url) noexcept;

    // A file or a directory shown selected in the file manager: Finder on
    // macOS (open -R); on Linux the directory that holds it opened
    // (xdg-open: the freedesktop FileManager1 interface that selects it is
    // on D-Bus, which io has no client of)
    SGCL_API expected<void, error> reveal(string_view path) noexcept;

    namespace detail {
#if !defined(__APPLE__)
        // The freedesktop.org Trash specification 1.0: a path percent-
        // encoded as a URL's path (RFC 2396's unreserved and '/' bare)
        SGCL_API std::string trash_escape(std::string_view p) noexcept;

        // The top directory of the mount a path is on: its parents walked
        // up while the device stays the same
        SGCL_API string mount_top(const string& absolute, dev_t device) noexcept;

        // A trash directory made ready: files/ and info/ in it, 0700
        SGCL_API bool trash_ready(const string& trash) noexcept;

        // A trash at the top of a mount, which other users reach too, made
        // ready and found to be this user's: the trash, then its files/ and
        // its info/, each made when missing (0700) and then required to be
        // a directory (lstat: a symbolic link is none) owned by the user
        // that neither the group nor the others may write to, before
        // anything is made in it. Insecure when it is not: it is not used
        // (the specification, and GLib's trash, refuse it), since another
        // user may have made it first, as a link to a place of theirs or a
        // directory they can write to (audit io-slog 2). A read permission
        // is allowed: a FAT or exFAT mount shows its directories 0755 (the
        // mount's umask=022), all of them the mounting user's
        enum class TrashReady {
            ready,
            insecure,
            failed   // errno: a mkdir or lstat that failed
        };

        SGCL_API TrashReady trash_ready_owned(const string& trash) noexcept;

        // The file moved into a trash: an info file made first with a name
        // no other entry has (O_EXCL), then the rename; the info removed
        // when the rename fails. `shown` is the path the info records
        // (absolute in the home trash, relative to the mount's top in
        // another). The path in the trash, or the rename's errno
        SGCL_API expected<string, error> trash_into(const string& trash, const string& path, const std::string& shown) noexcept;
#endif
    }

    // A file or a directory moved to the user's trash, from which the user
    // can put it back: NSFileManager's trashItemAtURL on macOS (Finder's
    // Put Back knows it), the freedesktop.org Trash specification on Linux
    // (the home trash, or the trash at the top of the mount the file is on,
    // .Trash/$uid or .Trash-$uid, as the specification orders); Qt's
    // QFile::moveToTrash. The path the item has in the trash
    SGCL_API expected<string, error> move_to_trash(string_view path) noexcept;
}
