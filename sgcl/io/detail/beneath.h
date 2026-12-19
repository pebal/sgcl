//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cerrno>
#include <cstddef>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// Files made and opened under a directory from names that come from outside
// (an archive's entries, a request's path; DESIGN 540, the audit's group b):
// the name checked as text (is_local_path) is not enough, because a part of
// it may be a symbolic link on disk, made a moment ago by the same archive,
// and the kernel follows it where the text does not go ("a" -> ".", then
// "t" -> "a/..", then "t/x": x lands beside the directory). So every part is
// opened relative to the descriptor of the one before it, from the root's,
// with O_NOFOLLOW: a link anywhere below the root is refused (ELOOP), never
// followed. The root's own path is the caller's and is followed as given.
// The same walk on every POSIX system; Linux's openat2(RESOLVE_BENEATH) and
// macOS's O_NOFOLLOW_ANY do it in one call, and either may replace the walk
// later without a change to its callers.
//
// The functions answer as the system calls do: a descriptor, or -1 with
// errno: ELOOP for a link met, anything else the call's own. Plain memory:
// no tracked word, the strings on the stack of the call.
namespace sgcl::inline v1::io::detail {
    // A descriptor owned: closed when it goes
    class UniqueFd {
    public:
        UniqueFd() noexcept = default;

        explicit UniqueFd(int fd) noexcept
        : _fd(fd) {
        }

        UniqueFd(UniqueFd&& o) noexcept
        : _fd(std::exchange(o._fd, -1)) {
        }

        SGCL_API UniqueFd& operator=(UniqueFd&& o) noexcept;

        UniqueFd(const UniqueFd&) = delete;
        UniqueFd& operator=(const UniqueFd&) = delete;

        ~UniqueFd() {
            reset();
        }

        int get() const noexcept {
            return _fd;
        }

        explicit operator bool() const noexcept {
            return _fd >= 0;
        }

        // The descriptor handed over: no longer closed here
        int release() noexcept {
            return std::exchange(_fd, -1);
        }

        // errno kept: a close after a failed call does not hide the call's error
        SGCL_API void reset(int fd = -1) noexcept;

    private:
        int _fd = -1;
    };

    // The parts of a relative name, each a directory's entry: "." and empty
    // ones left out, ".." taking the part before it back (lexically: no
    // part is a link, the walk refuses links). False, and nothing to walk,
    // for a name that is not local (is_local_path: absolute, a NUL, a '\',
    // a ".." above the start); "" and "." are local and have no parts.
    SGCL_API bool beneath_parts(std::string_view rel, std::vector<std::string_view>& parts) noexcept;

    // How a directory of a walk is opened: for lookups only, so that a
    // directory one may search but not list (0311) is walked as the kernel
    // walks it (O_PATH on Linux, O_SEARCH of POSIX on macOS; O_RDONLY where
    // neither is), never through a link (O_NOFOLLOW). The *at calls take
    // such a descriptor; reading its listing does not
#if defined(O_PATH)
    inline constexpr int BeneathDirectoryFlags = O_PATH | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC;
#elif defined(O_SEARCH)
    inline constexpr int BeneathDirectoryFlags = O_SEARCH | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC;
#else
    inline constexpr int BeneathDirectoryFlags = O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC;
#endif

    namespace beneath {
        SGCL_API int openat_retry(int dir, const char* name, int flags, mode_t mode = 0) noexcept;

        // A part that would not open as a directory without following:
        // ELOOP when it is a link. Linux answers ENOTDIR to O_DIRECTORY on
        // a link before it looks at O_NOFOLLOW, macOS ELOOP; one code here
        SGCL_API void name_the_link(int dir, const char* name) noexcept;
    }

    // The directory of parts [first, count) under dir_fd, each part opened
    // from the one before with O_NOFOLLOW (a link: ELOOP); a part missing
    // made with `mode` (umask applied) when `make`, a part made by another
    // meanwhile taken as it is. A descriptor for lookups and the *at calls
    // (BeneathDirectoryFlags; with no part to open, a duplicate of dir_fd),
    // or -1 and errno when it fails
    SGCL_API int open_parts_from(int dir_fd, const std::vector<std::string_view>& parts, size_t first, size_t count, bool make, mode_t mode = 0777) noexcept;

    // The directory of the first `count` parts under root_fd (mkdir -p
    // beneath when `make`): open_parts_from the root
    inline int open_parts_beneath(int root_fd, const std::vector<std::string_view>& parts, size_t count, bool make, mode_t mode = 0777) noexcept {
        return open_parts_from(root_fd, parts, 0, count, make, mode);
    }

    // Whether a symbolic link in the directory open at dir_fd, `depth`
    // directories below the root (0: the root itself), with `target`
    // resolves to a place under the root, the way the kernel resolves it,
    // and keeps resolving there whatever is made later: the parts walked
    // from the link's directory, each looked up in the descriptor of the
    // directory before it (no path is joined, so no length limit hides a
    // part), a ".." the directory's own ".." and one level fewer (a ".."
    // at the root a no); a link met on disk read and followed (40 at most,
    // Linux's MAXSYMLINKS; more is a no); an absolute or empty target a
    // no. From a part that does not exist (ENOENT) or is not a directory (a
    // file, ENOTDIR) on, the rest is text, and a ".." in it is a no:
    // something made there later (a link where the part is missing, or
    // where a file is replaced) would decide where the ".." goes. Any
    // other failure of a lookup (EACCES, EIO, ENAMETOOLONG) is a no. Two
    // system calls a part at most, a link's text read once: linear in the
    // target and the texts of the links met. For a link about to be made:
    // what the text check of its target cannot see are links already on
    // disk (a former extraction's "a" -> "." under a new "t" -> "a/..");
    // the directory is not changed meanwhile by another process (a
    // directory moved away under the walk takes its ".." with it, as it
    // takes the link made after the check)
    SGCL_API bool link_resolves_beneath_at(int dir_fd, size_t depth, std::string_view target) noexcept;

    // The same for a link at `dir` under root_fd (a name of real
    // directories, "" for the root itself): the directory opened from the
    // root first; a name that is not local, or a directory that is not
    // there, a no
    SGCL_API bool link_resolves_beneath(int root_fd, std::string_view dir, std::string_view target) noexcept;

    // The mode a file or a directory made from outside data gets: the
    // permission bits (0777); setuid and setgid never, the sticky bit of a
    // directory kept (it narrows who may delete in it, it grants nothing);
    // all twelve bits only with keep_special, which the caller asks for only
    // where it also makes the owner the one the data names (a set-id file
    // runs as its owner: as the user who unpacks, root among them, with
    // whatever the data holds)
    SGCL_API unsigned safe_mode(unsigned mode, bool directory, bool keep_special = false) noexcept;

    // The name of a temporary file beside `base`, base's own directory
    // entry: "." + base + ".tmp-" + ten random characters, base cut so that
    // the whole fits a name of 255 bytes (NAME_MAX of the systems here; a
    // base that does fit as a name of its own then fits as a temporary
    // too), cut at the start of a UTF-8 sequence (APFS refuses a name that
    // is not UTF-8). The randomness only keeps names apart: the file is
    // made with O_EXCL, which no name taken first can turn aside
    SGCL_API void temp_name_beside(std::string_view base, std::string& name) noexcept;

    // A new file in the directory dir_fd for writing, under a name no file
    // had: O_WRONLY|O_CREAT|O_EXCL|O_CLOEXEC, so that a name there already
    // (a file, a symbolic link to anywhere, a FIFO that would block the
    // open) is never opened but tried again under another (temp_name_beside;
    // 100 tries, then EEXIST). Its descriptor and its name in `name`, or -1
    // and errno. `mode` as open takes it (the umask applied)
    SGCL_API int create_exclusive_temp(int dir_fd, std::string_view base, std::string& name, mode_t mode = 0666) noexcept;

    // A file written beside its path and put in its place when whole (the
    // way a file at a path is replaced: codec::save, gzip's files, http's
    // response::save, io's atomic write_file): the directory of `path`
    // opened once (the caller's path, followed as given), a temporary made
    // in it by create_exclusive_temp, and at commit() the temporary renamed
    // over the path's last element in that same directory (renameat): what
    // the path named before, a symbolic link among them, is replaced, never
    // written through, and a reader sees the old file or the whole new one.
    // Not committed, the temporary is removed when this goes. Plain memory
    // and one descriptor: on a stack, a task's frame
    class TempBeside {
    public:
        TempBeside() noexcept = default;
        TempBeside(const TempBeside&) = delete;
        TempBeside& operator=(const TempBeside&) = delete;

        ~TempBeside() {
            discard();
        }

        // The directory opened and the temporary made: its descriptor, which
        // the caller owns and closes (the data is the caller's to write), or
        // -1 and errno. A path that ends in '/' or names no file ("", ".",
        // "..") is EISDIR. `sync_directory`: the directory opened so that it
        // can be synced (for reading; a directory one may search and not
        // list is then EACCES), else for lookups only
        SGCL_API int open(std::string_view path, mode_t mode = 0666, bool sync_directory = false) noexcept;

        // The temporary renamed over the path: true, or false and errno (the
        // temporary still there, removed by discard or the destructor)
        SGCL_API bool commit() noexcept;

        // The temporary removed (when not committed); errno kept
        SGCL_API void discard() noexcept;

        // The directory's descriptor (for a sync after commit), -1 before open
        int directory() const noexcept {
            return _dir.get();
        }

        // The temporary's name in the directory, "" once committed or
        // discarded (for an error's text)
        const std::string& temp_name() const noexcept {
            return _temp;
        }

    private:
        UniqueFd _dir;
        std::string _leaf;
        std::string _temp;
    };

    // A file at a path the caller does not choose the name of (a name
    // others know: a download's ".part" kept to be continued), opened
    // without following a link and without waiting on a FIFO: O_NOFOLLOW
    // and O_NONBLOCK added to `flags` (with O_CLOEXEC), then refused unless
    // it is a regular file the process's user owns (another user's file in
    // a shared directory would be written, and then renamed into place,
    // still theirs) with one name only (a hard link planted at the name to
    // one of the user's own files, ~/.zshrc, would have the rest of a
    // download appended to it; macOS has no protected_hardlinks);
    // O_NONBLOCK taken off again. Its descriptor, or -1 and errno: ELOOP
    // for a link, EINVAL for a file that is no regular file, EPERM for
    // another user's or one of more names. The checks look at the file once
    // it is open, so `flags` must not hold O_TRUNC or O_CREAT: the open
    // would truncate or make before the refusal
    SGCL_API int open_own_regular(const char* path, int flags, mode_t mode = 0) noexcept;

    // A file made new at a path others may know the name of: whatever is
    // there removed first (a file, a link: the link itself, never what it
    // points to; a FIFO), then made with O_CREAT|O_EXCL, which a link or a
    // FIFO put there again meanwhile refuses (EEXIST) rather than follows.
    // Its descriptor (O_WRONLY|O_CLOEXEC), or -1 and errno
    SGCL_API int create_fresh(const char* path, mode_t mode = 0666) noexcept;
}
