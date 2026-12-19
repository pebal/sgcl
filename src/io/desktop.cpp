//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/io/desktop.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/string.h>
#include <sgcl/io/desktop.h>
#include <sgcl/io/error.h>
#include <sgcl/io/exec.h>
#include <sgcl/io/fs.h>
#include <src/io/detail/c_text.h>
#include <src/io/detail/apple_foundation.h>
#include <src/io/simulated_disk_state.h>   // sim_disk_here

#include <cerrno>
#include <cstddef>
#include <string_view>
#include <system_error>
#if SGCL_SIMULATION
#include <src/sim/hooks.h>
#endif

namespace sgcl::inline v1::io {
    namespace detail {
        // run()'s std::system_error (async's rule 5) cannot come here
        // (DESIGN 1151): it is thrown by a start of the scheduler's workers,
        // which run makes only for a command's copying tasks (a stream given
        // to in, out or err), its stop's watcher (a stop that can be
        // requested) and the wait for its copies; the commands of launch and
        // reveal, its only callers, set none of them, so start spawns the
        // child alone and the wait is process::wait, which throws nothing
        // for a process it made
        expected<void, error> desktop_command(const char* op, const string& target, io::command c) noexcept {
            // rules-lint: ok E7: launch and reveal start no copying task and no stop watcher: run() makes no worker, so nothing is rethrown (DESIGN 1151, the reason above)
            auto r = c.run();
            if (!r) {
                return fail(error(r.error().code(), op, target));
            }
            return {};
        }
    }

    expected<void, error> launch(string_view given) noexcept {
        if (io::detail::nul_inside(given)) [[unlikely]] {   // the system would end it at the NUL (DESIGN 997)
            return io::detail::nul_refused("launch", given);
        }
        const string path_or_url(given);   // the error's text and the command's argument
        const bool file = exists(path_or_url);
        if (!file && !detail::has_scheme(path_or_url.as_string_view())) {
            // rules-lint: ok K5: only a text that names no file and has no scheme comes here: by the page a path, never a URL
            return detail::fail(error(std::make_error_code(std::errc::no_such_file_or_directory), "launch", path_or_url));
        }
        const string target = file ? detail::not_an_option(path_or_url) : path_or_url;
#if defined(__APPLE__)
        return detail::desktop_command("launch", path_or_url, io::command("open", target));
#else
        return detail::desktop_command("launch", path_or_url, io::command("xdg-open", target));
#endif
    }

    expected<void, error> reveal(string_view given) noexcept {
        if (io::detail::nul_inside(given)) [[unlikely]] {   // the system would end it at the NUL (DESIGN 997)
            return io::detail::nul_refused("reveal", given);
        }
        const string path(given);   // the error's text and the command's argument
        struct ::stat st;
        if (::lstat(path.c_str(), &st) != 0) {
            return detail::fail(last_error("reveal", path));
        }
#if defined(__APPLE__)
        return detail::desktop_command("reveal", path, io::command("open", "-R", detail::not_an_option(path)));
#else
        string dir = S_ISDIR(st.st_mode) ? path : io::path::dir(path);
        return detail::desktop_command("reveal", path, io::command("xdg-open", detail::not_an_option(dir)));
#endif
    }

    namespace detail {
#if (!defined(__APPLE__))
        std::string trash_escape(std::string_view p) noexcept {
            static constexpr char hex[] = "0123456789ABCDEF";
            std::string out;
            for (unsigned char c : p) {
                const bool bare = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '/' || c == '-' ||
                                  c == '_' || c == '.' || c == '!' || c == '~' || c == '*' || c == '\'' || c == '(' || c == ')';
                if (bare) {
                    out += char(c);
                } else {
                    out += '%';
                    out += hex[c >> 4];
                    out += hex[c & 15];
                }
            }
            return out;
        }

        string mount_top(const string& absolute, dev_t device) noexcept {
            string at = absolute;
            for (;;) {
                string parent = io::path::dir(at);
                struct ::stat st;
                if (parent == at || ::stat(parent.c_str(), &st) != 0 || st.st_dev != device) {
                    return at;
                }
                at = parent;
            }
        }

        bool trash_ready(const string& trash) noexcept {
            for (const char* sub : {"", "/files", "/info"}) {
                std::string p = trash.str() + sub;
                if (::mkdir(p.c_str(), 0700) != 0 && errno != EEXIST) {
                    return false;
                }
            }
            return true;
        }

        TrashReady trash_ready_owned(const string& trash) noexcept {
            for (const char* sub : {"", "/files", "/info"}) {
                const std::string p = trash.str() + sub;
                if (::mkdir(p.c_str(), 0700) != 0 && errno != EEXIST) {
                    return TrashReady::failed;
                }
                struct ::stat st;
                if (::lstat(p.c_str(), &st) != 0) {
                    return TrashReady::failed;
                }
                if (!S_ISDIR(st.st_mode) || st.st_uid != ::getuid() || (st.st_mode & 022) != 0) {
                    return TrashReady::insecure;
                }
            }
            return TrashReady::ready;
        }

        expected<string, error> trash_into(const string& trash, const string& path, const std::string& shown) noexcept {
            const string name = io::path::base(path);
            char date[32];
#if SGCL_SIMULATION
            const std::time_t now = std::time_t(sim::detail::wall_now_ns() / 1000000000);   // the run's wall clock
#else
            const std::time_t now = std::time(nullptr);
#endif
            std::tm local;
            ::localtime_r(&now, &local);
            std::strftime(date, sizeof date, "%Y-%m-%dT%H:%M:%S", &local);
            const std::string info = "[Trash Info]\nPath=" + trash_escape(shown) + "\nDeletionDate=" + date + "\n";
            for (int n = 1; n < 100000; ++n) {
                std::string entry = name.str();
                if (n > 1) {
                    entry += "." + std::to_string(n);
                }
                const std::string info_path = trash.str() + "/info/" + entry + ".trashinfo";
                int fd = ::open(info_path.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
                if (fd < 0) {
                    if (errno == EEXIST) {
                        continue;
                    }
                    return fail(last_error("move_to_trash", string(info_path)));
                }
                const bool written = ::write(fd, info.data(), info.size()) == ssize_t(info.size());
                ::close(fd);
                const std::string target = trash.str() + "/files/" + entry;
                if (!written || ::rename(path.c_str(), target.c_str()) != 0) {
                    const int e = written ? errno : EIO;
                    ::unlink(info_path.c_str());
                    errno = e;
                    return fail(last_error("move_to_trash", path));
                }
                return string(target);
            }
            return fail(error(std::make_error_code(std::errc::file_exists), "move_to_trash", path));
        }
#endif
    }

    expected<string, error> move_to_trash(string_view given) noexcept {
        if (io::detail::nul_inside(given)) [[unlikely]] {   // the system would end it at the NUL (DESIGN 997)
            return io::detail::nul_refused("move_to_trash", given);
        }
        const string path(given);   // the error's text, the trash's record
        // the trash is the real file system's (lstat, rename, NSFileManager):
        // on a simulated disk the path names the disk's file, so the call is
        // refused before the system is asked, never acting on the host's file
        // of that name; in a run of sgcl::sim it fails the run too (DESIGN 1585)
#if SGCL_SIMULATION
        if (sim::detail::running()) [[unlikely]] {
            sim::detail::escape("io::move_to_trash: the trash of the real file system in a simulation run");
        }
#endif
        if (detail::sim_disk_here()) [[unlikely]] {
            return detail::fail(error(std::make_error_code(std::errc::not_supported), "move_to_trash", path));
        }
        struct ::stat st;
        if (::lstat(path.c_str(), &st) != 0) {
            return detail::fail(last_error("move_to_trash", path));
        }
#if defined(__APPLE__)
        namespace objc = detail::objc;
        objc::Pool pool;
        objc::Object manager_class = objc::objc_class("NSFileManager");
        objc::Object url_class = objc::objc_class("NSURL");
        objc::Object text = objc::string_of(path.data(), path.size());
        if (!manager_class || !url_class || !text) {
            return detail::fail(error(std::make_error_code(std::errc::not_supported), "move_to_trash", path));
        }
        objc::Object manager = objc::send<objc::Object>(manager_class, "defaultManager");
        objc::Object url = objc::send<objc::Object, objc::Object>(url_class, "fileURLWithPath:", text);
        objc::Object moved = nullptr;
        objc::Object failure = nullptr;
        const bool ok = objc::send<objc::Bool, objc::Object, objc::Object*, objc::Object*>(manager, "trashItemAtURL:resultingItemURL:error:", url, &moved, &failure);
        if (!ok) {
            // NSError: a POSIX code when its domain is NSPOSIXErrorDomain or
            // its underlying error is one; Cocoa's codes of a file mapped
            int code = EIO;
            if (failure) {
                objc::Object domain = objc::send<objc::Object>(failure, "domain");
                const char* d = objc::chars_of(domain);
                const long c = objc::send<long>(failure, "code");
                if (d && std::string_view(d) == "NSPOSIXErrorDomain") {
                    code = int(c);
                } else if (c == 4 || c == 260) {   // NSFileNoSuchFileError, NSFileReadNoSuchFileError
                    code = ENOENT;
                } else if (c == 513 || c == 257) {   // NSFileWriteNoPermissionError, NSFileReadNoPermissionError
                    code = EACCES;
                } else if (c == 3328) {   // NSFeatureUnsupportedError: a volume without a trash
                    code = ENOTSUP;
                }
            }
            return detail::fail(error(error_code(code, std::system_category()), "move_to_trash", path));
        }
        objc::Object moved_path = moved ? objc::send<objc::Object>(moved, "path") : nullptr;
        const char* where = objc::chars_of(moved_path);
        return string(where ? where : "");
#else
        string absolute = path;
        if (!io::path::is_abs(absolute)) {
            auto cwd = working_dir();
            if (!cwd) {
                return detail::fail(error(cwd.error().code(), "move_to_trash", path));
            }
            absolute = io::path::join(*cwd, path);
        }
        absolute = io::path::clean(absolute);
        // the home trash, $XDG_DATA_HOME/Trash, when the file is on its device
        auto data = detail::xdg_home("XDG_DATA_HOME", ".local/share", "move_to_trash");
        if (data) {
            const string home_trash = io::path::join(*data, "Trash");
            struct ::stat home_st;
            if (::mkdir(data->c_str(), 0700) == 0 || errno == EEXIST) {
                if (::stat(data->c_str(), &home_st) == 0 && home_st.st_dev == st.st_dev && detail::trash_ready(home_trash)) {
                    return detail::trash_into(home_trash, absolute, absolute.str());
                }
            }
        }
        // the mount's own: $top/.Trash/$uid when $top/.Trash is a directory
        // with the sticky bit and no link, else $top/.Trash-$uid
        const string top = detail::mount_top(absolute, st.st_dev);
        const std::string uid = std::to_string(::getuid());
        auto shown = io::path::rel(top, absolute);
        if (!shown) {
            return detail::fail(shown);
        }
        struct ::stat shared;
        const string shared_dir = io::path::join(top, ".Trash");
        if (::lstat(shared_dir.c_str(), &shared) == 0 && S_ISDIR(shared.st_mode) && (shared.st_mode & S_ISVTX)) {
            const string mine = io::path::join(shared_dir, string(uid));
            if (detail::trash_ready_owned(mine) == detail::TrashReady::ready) {
                return detail::trash_into(mine, absolute, shown->str());
            }
        }
        const string own = io::path::join(top, string(".Trash-" + uid));
        if (const auto ready = detail::trash_ready_owned(own); ready != detail::TrashReady::ready) {
            if (ready == detail::TrashReady::insecure) {
                return detail::fail(error(errc::insecure_path, "move_to_trash", own));
            }
            return detail::fail(last_error("move_to_trash", own));
        }
        return detail::trash_into(own, absolute, shown->str());
#endif
    }
}

namespace sgcl::inline v1::io {
    namespace detail {
        bool has_scheme(std::string_view s) noexcept {
            size_t colon = s.find(':');
            if (colon == std::string_view::npos || colon < 2) {   // "C:" is a drive, not a scheme
                return false;
            }
            auto alpha = [](char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); };
            if (!alpha(s[0])) {
                return false;
            }
            for (size_t i = 1; i < colon; ++i) {
                const char c = s[i];
                if (!alpha(c) && !(c >= '0' && c <= '9') && c != '+' && c != '-' && c != '.') {
                    return false;
                }
            }
            return true;
        }

        string not_an_option(const string& path) noexcept {
            if (!path.empty() && path.as_string_view()[0] == '-') {
                return string::concat("./", path);
            }
            return path;
        }
    }
}
