//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/detail/os.h>
#include <sgcl/io/error.h>
#include <sgcl/io/fs.h>
#include <sgcl/io/fs_file.h>
#include <sgcl/net/sftp/types.h>
#include <src/net/sftp/detail/protocol.h>
#include <sgcl/core/sorted_map.h>
#include <sgcl/io/virtual_fs.h>

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

// What an SFTP or a WebDAV server serves: an io::fs (DESIGN 625; the
// servers' own tree, its disk walk and its tree in memory, became io's:
// dir_fs, memory_fs, fs::resolve), seen as the protocols see a tree — paths
// of the tree as their components joined by "/", "" for the root; each call
// 0 or an errno value; open files by number (an io::fs_file each, at most
// what the server allows). A client's path goes through resolve first (as a
// chroot reads it: "/" the root, a relative path under the home, ".."
// stopping at the root, every link followed within the tree), so that what
// the calls take never leaves it.
namespace sgcl::inline v1::net::sftp::detail {
    // A directory's entry: its name and attributes (of the entry itself,
    // not of what a link points to)
    struct DirEntry {
        std::string name;
        Attrs attrs;
    };

    // The longest path of a client's taken (EINVAL past it); what it
    // resolves to is at most io's FsMaxResolved (PATH_MAX less its NUL, as
    // OpenSSH's sftp-server resolves by realpath, which stops at PATH_MAX):
    // a longer one is ENAMETOOLONG before any look at the tree
    inline constexpr size_t MaxResolved = 4096;

    // The attributes of io's file_info as they go on the wire
    SGCL_API Attrs attrs_of_info(const io::file_info& i) noexcept;

    // The errno value of an io error (the system's code; io's own codes as
    // the nearest: insecure_path as ELOOP, the link a race put on the way)
    SGCL_API int errno_of(const io::error& e) noexcept;

    // A tree served: an io::fs and the files open on it. Lives on the
    // session's stack (SFTP) or in the server's managed state (WebDAV)
    class Tree {
    public:
        Tree() noexcept = default;

        // The tree as a server uses it (io::detail::strict_fs): a name the
        // calls take never has a link followed on its way or at its end
        // (resolve followed them, within the tree); one put there since is
        // refused (errc::insecure_path, ELOOP here)
        SGCL_API explicit Tree(const io::fs& fs);

        SGCL_INLINE_HOT const io::fs& fs() const noexcept {
            return _fs;
        }

        // The number the next handle takes from (the tests: one near its end)
        SGCL_INLINE_HOT void next_handle(int n) noexcept {
            _next = n > 0 ? n : 1;
        }

        SGCL_INLINE_HOT size_t open_files() const noexcept {
            return _files.size();
        }

        SGCL_API int lstat(const std::string& rel, Attrs& out);

        // The lstat calls made (the tests: a READDIR's work, a batch's worth)
        SGCL_INLINE_HOT uint64_t lstats() const noexcept {
            return _lstats;
        }
        SGCL_API int readlink(const std::string& rel, std::string& out);
        SGCL_API int open(const std::string& rel, uint32_t pflags, uint32_t mode, int& handle);
        SGCL_API int read(int handle, uint64_t offset, uint8_t* buf, size_t n, size_t& got);
        SGCL_API int write(int handle, uint64_t offset, const uint8_t* data, size_t n);
        SGCL_API int fstat(int handle, Attrs& out);
        SGCL_API int fsetstat(int handle, const Attrs& a);
        SGCL_API int fsync(int handle);
        SGCL_API void close(int handle);
        SGCL_API int list(const std::string& rel, std::vector<DirEntry>& out);
        // A directory's names alone, each followed by a NUL, in read_dir's
        // order, appended to out (reserved once to their sum: never grown);
        // `count` their number. Nothing is stat'ed (an SFTP handle stats a
        // READDIR's batch when it is asked for)
        SGCL_API int names(const std::string& rel, std::string& out, size_t& count);
        SGCL_API int setstat(const std::string& rel, const Attrs& a, bool follow);
        SGCL_API int remove(const std::string& rel);
        SGCL_API int mkdir(const std::string& rel, uint32_t mode);
        SGCL_API int rmdir(const std::string& rel);
        SGCL_API int rename(const std::string& from, const std::string& to, bool replace);
        SGCL_API int symlink(const std::string& target, const std::string& link);
        SGCL_API int link(const std::string& from, const std::string& to);
        SGCL_API int statvfs(const std::string& rel, file_system_info& out);

        // Every file open closed (the session's end)
        SGCL_API void close_all() noexcept;

    private:
        // An open file's state, or null
        SGCL_API const io::fs_file* _file(int handle) const noexcept;

        io::fs _fs;
        sorted_map<int, io::fs_file> _files;
        int _next = 1;
        uint64_t _lstats = 0;
    };

    // The client's path resolved within the tree: `rel`, components with no
    // link among them (the last one followed too when follow_last). 0, or an
    // errno value: ENOENT for a directory on the way that is not there,
    // ENOTDIR, ELOOP past 40 links, EINVAL for a path with a NUL or past
    // MaxResolved bytes, ENAMETOOLONG for one (with the home) past io's
    // FsMaxResolved or an element past 255 bytes, or when a link takes it
    // past FsMaxResolved
    SGCL_API int resolve(Tree& t, std::string_view path, std::string_view home, bool follow_last, std::string& rel);
}
