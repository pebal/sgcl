//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/io/fs.h>
#include <sgcl/net/sftp/detail/codes.h>
#include <sgcl/net/sftp/types.h>
#include <sgcl/net/error.h>
#include <src/net/ssh/detail/wire.h>
#include <sgcl/io/error.h>

#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <string_view>
#include <sys/stat.h>
#include <system_error>
#include <utility>

// SFTP version 3 (draft-ietf-secsh-filexfer-02), the version OpenSSH
// speaks, without I/O: the packets' numbers and framing, the attributes both
// ways, the status codes and their errno values, the extensions of OpenSSH's
// PROTOCOL this module speaks. Over the wire types of ssh/detail/wire.h.
namespace sgcl::inline v1::net::sftp::detail {
    using ssh::detail::Bytes;
    using ssh::detail::Reader;
    using ssh::detail::Span;
    using ssh::detail::Writer;
    using ssh::detail::load32;
    using ssh::detail::store32;

    // Version, the packets' types, the flags, the status codes, MaxPacket and MaxData: codes.h

    // The extensions of OpenSSH this module speaks, with their versions
    inline constexpr std::pair<std::string_view, std::string_view> extensions[] = {
        {"posix-rename@openssh.com", "1"},
        {"statvfs@openssh.com", "2"},
        {"fstatvfs@openssh.com", "2"},
        {"hardlink@openssh.com", "1"},
        {"fsync@openssh.com", "1"},
        {"lsetstat@openssh.com", "1"},
        {"limits@openssh.com", "1"},
        {"expand-path@openssh.com", "1"},
        {"home-directory", "1"},
    };

    // The attributes as they go on the wire
    struct Attrs {
        uint32_t flags = 0;
        uint64_t size = 0;
        uint32_t uid = 0;
        uint32_t gid = 0;
        uint32_t permissions = 0;   // with the file type's bits (S_IFMT), as OpenSSH sends them
        uint32_t atime = 0;
        uint32_t mtime = 0;
    };

    SGCL_API void write_attrs(Writer& w, const Attrs& a);

    // The attributes read; extended pairs passed over (at most 1024 of them)
    SGCL_API bool read_attrs(Reader& r, Attrs& a) noexcept;

    SGCL_INLINE_HOT io::file_type type_of_mode(uint32_t m) noexcept {
        switch (m & S_IFMT) {
            case S_IFREG: return io::file_type::regular;
            case S_IFDIR: return io::file_type::directory;
            case S_IFLNK: return io::file_type::symlink;
            case S_IFBLK: return io::file_type::block;
            case S_IFCHR: return io::file_type::character;
            case S_IFIFO: return io::file_type::fifo;
            case S_IFSOCK: return io::file_type::socket;
        }
        return io::file_type::unknown;
    }

    SGCL_INLINE_HOT uint32_t mode_of_type(io::file_type t) noexcept {
        switch (t) {
            case io::file_type::regular: return S_IFREG;
            case io::file_type::directory: return S_IFDIR;
            case io::file_type::symlink: return S_IFLNK;
            case io::file_type::block: return S_IFBLK;
            case io::file_type::character: return S_IFCHR;
            case io::file_type::fifo: return S_IFIFO;
            case io::file_type::socket: return S_IFSOCK;
            default: return 0;
        }
    }

    SGCL_API file_info info_of(const Attrs& a, std::string_view name);

    // A set_stat's attributes on the wire; the times take what the other
    // one of them was from `now_info` when only one is set
    SGCL_API Attrs attrs_of(const attributes& at, const file_info* current = nullptr);

    // A status as the errno value io's predicates read (is_not_found,
    // is_permission), or net's own codes for what errno has no name for
    SGCL_INLINE_HOT error_code status_error(uint32_t code) noexcept {
        switch (code) {
            case FxNoSuchFile: return error_code(ENOENT, std::system_category());
            case FxPermissionDenied: return error_code(EACCES, std::system_category());
            case FxOpUnsupported: return error_code(ENOTSUP, std::system_category());
            case FxEof: return make_error_code(io::errc::unexpected_eof);
            case FxNoConnection:
            case FxConnectionLost: return make_error_code(io::errc::closed);
            case FxBadMessage: return net::make_error_code(net::errc::sftp_protocol);
            default: return net::make_error_code(net::errc::sftp_failure);
        }
    }

    // An errno value of the server's file system as a status
    SGCL_INLINE_HOT uint32_t status_of_errno(int e) noexcept {
        switch (e) {
            case 0: return FxOk;
            case ENOENT:
            case ENOTDIR:
            case ELOOP:
            case ENAMETOOLONG: return FxNoSuchFile;
            case EACCES:
            case EPERM:
            case EROFS: return FxPermissionDenied;
            case ENOSYS:
            case ENOTSUP: return FxOpUnsupported;
            default: return FxFailure;
        }
    }

    SGCL_INLINE_HOT const char* status_text(uint32_t code) noexcept {
        switch (code) {
            case FxOk: return "Success";
            case FxEof: return "End of file";
            case FxNoSuchFile: return "No such file";
            case FxPermissionDenied: return "Permission denied";
            case FxFailure: return "Failure";
            case FxBadMessage: return "Bad message";
            case FxNoConnection: return "No connection";
            case FxConnectionLost: return "Connection lost";
            case FxOpUnsupported: return "Operation unsupported";
        }
        return "Unknown status";
    }

    // A packet started: its length's place, its type and (but INIT and
    // VERSION) its id; end_packet fills the length
    SGCL_INLINE_HOT size_t begin_packet(Writer& w, uint8_t type) {
        size_t at = w.begin_string();
        w.u8(type);
        return at;
    }

    SGCL_INLINE_HOT void end_packet(Writer& w, size_t at) noexcept {
        w.end_string(at);
    }
}
