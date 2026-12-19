//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/async/coroutine.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/text_checks.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/family.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/string.h>
#include <sgcl/io/detail/bind.h>
#include <sgcl/io/error.h>
#include <sgcl/io/family.h>
#include <sgcl/io/file.h>
#include <sgcl/core/root_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/core/aliases.h>
#include <sgcl/io/mixin/reader.h>
#include <sgcl/io/mixin/writer.h>
#include <sgcl/io/reader.h>

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <pwd.h>
#include <stdexcept>
#include <string>
#include <string_view>
#include <unistd.h>
#if defined(__APPLE__)
#include <crt_externs.h>
#include <mach-o/dyld.h>
#endif

namespace sgcl::inline v1::io {
    // The process and its environment (os): arguments, variables,
    // directories the platform names, the standard streams.

    // The command line, argv[0] first: from the platform (the loader's
    // copy on macOS, /proc on Linux), no main needed
    SGCL_API vector<string> args() noexcept;

    // A variable: its value, nullopt when unset (an empty value is a
    // value) and for a name no variable can have (empty, holding '=' or a
    // NUL, which the system would cut or split and so read another
    // variable; DESIGN 1512); set and unset
    SGCL_API optional<string> getenv(string_view name) noexcept;

    namespace detail {
        // What env's exception calls the type it wanted
        template<class T>
        const char* env_type_name() noexcept {
            if constexpr (std::is_same_v<T, bool>) {
                return "a bool";
            } else if constexpr (std::is_integral_v<T> && std::is_signed_v<T>) {
                return "an integer";
            } else if constexpr (std::is_integral_v<T>) {
                return "an unsigned integer";
            } else if constexpr (std::is_floating_point_v<T>) {
                return "a number";
            } else if constexpr (std::is_same_v<T, duration>) {
                return "a duration";
            } else {
                return "a value of its type";
            }
        }

        // The text as a T: sgcl::parse for bool and the numbers, read in
        // place; T::parse(const string&) for the rest (duration among
        // them), a string made of the text; the reason it is not one, as
        // the error's message
        template<class T>
        expected<T, string> env_value(string_view text) {
            if constexpr (std::is_arithmetic_v<T>) {
                auto v = sgcl::parse<T>(text);
                if (!v) {
                    return unexpected(v.error().message());
                }
                return *v;
            } else {
                auto v = T::parse(string(text));
                if (!v) {
                    return unexpected(string(v.error().message()));
                }
                return T(*v);
            }
        }

        // The variable's value in place, for env<T>: true with the
        // process's value, read before any later change of the environment
        // (an empty view when it is unset or the name names no variable,
        // getenv's check); false in a simulated run on its thread, where
        // the machine's value is read through getenv. No string made a
        // call (DESIGN 1512)
        SGCL_API bool env_in_place(string_view name, string_view& value) noexcept;
    }

    // A variable as a value of the fallback's type, the fallback when the
    // variable is unset or empty: `int port = io::env("PORT", 8080)`,
    // `duration t = io::env("TIMEOUT", 5s)`. bool and the numbers are
    // read as sgcl::parse reads them, any other T by T::parse(const
    // string&) (duration's is Go's text). A value that is set and is no
    // T is the program's configuration gone wrong, not data to recover
    // from: std::invalid_argument, with the name, the value and the type,
    // the name, the value and the reason written as a message writes text
    // from outside (controls, the controls of bidirectional text, the line
    // and paragraph separators and bytes that are not UTF-8 as \xHH).
    // A text fallback takes the string form below; a std::string_view,
    // which converts to a string only explicitly, is refused here at the
    // call and spelled io::env(name, string(sv)) (DESIGN 985). A name no
    // variable can have gives the fallback, as getenv answers it; the
    // process's value is read in place, a simulated run's machine's
    // through getenv (DESIGN 909, 1512)
    template<class T>
        requires(!std::is_convertible_v<const T&, string> && !std::is_convertible_v<const T&, string_view>)
    T env(string_view name, const T& fallback) {
        string_view text;
        optional<string> run;   // a simulated run's value, a copy (getenv)
        if (!detail::env_in_place(name, text)) [[unlikely]] {
            run = io::getenv(name);
            text = run ? run->as_string_view() : string_view();
        }
        if (text.empty()) {
            return fallback;
        }
        auto r = detail::env_value<T>(text);
        if (!r) {
            // the name and the value are text from outside: written into the
            // message through core's escape_controls (RULES 4 "Errors"), and
            // so is the reason, which a program's T::parse may make of the
            // value (DESIGN 1579)
            std::string m = "sgcl::io::env: ";
            sgcl::detail::append_escaped_controls(m, name);
            m += "=\"";
            sgcl::detail::append_escaped_controls(m, text);
            m += "\" is not ";
            m += detail::env_type_name<T>();
            m += ": ";
            sgcl::detail::append_escaped_controls(m, std::string_view(r.error().data(), r.error().size()));
            throw std::invalid_argument(m);
        }
        return *r;
    }

    // A span of <chrono> (`5s`, `250ms`) as the fallback: the value a
    // sgcl::duration, read as duration reads Go's text ("1.5s", "2m")
    template<class Rep, class Period>
    SGCL_INLINE_HOT duration env(string_view name, std::chrono::duration<Rep, Period> fallback) {
        return env<duration>(name, duration(fallback));
    }

    // The text form: the variable, or the fallback when it is unset or empty
    SGCL_API string env(string_view name, const string& fallback) noexcept;

    SGCL_API expected<void, error> setenv(string_view name, string_view value) noexcept;

    SGCL_API expected<void, error> unsetenv(string_view name) noexcept;

    SGCL_API vector<pair<string, string>> environ() noexcept;

    // "$NAME" and "${NAME}" in s replaced by the variable, unset ones by
    // ""; a name is letters, digits and '_'
    SGCL_API string expand_env(string_view text) noexcept;

    SGCL_API expected<string, error> working_dir() noexcept;

    SGCL_API expected<void, error> chdir(string_view path) noexcept;

    // The user's home ($HOME, else the password database); the
    // platform's directories for a program's cache and configuration
    // (~/Library/Caches and ~/Library/Application Support on macOS,
    // $XDG_CACHE_HOME or ~/.cache and $XDG_CONFIG_HOME or ~/.config
    // elsewhere, a variable that is no absolute path ignored, as the XDG
    // base directory specification says and xdg_home does: audit io-rest
    // 12); the temporary directory ($TMPDIR, else /tmp). The database is
    // read through the process's own user (src/io/detail/user.h:
    // getpwuid_r, kept once read), never getpwuid, whose static buffer
    // another thread's lookup overwrites (audit io-rest 12). In a run of
    // sgcl::sim, on its thread: the machine's HOME, else the home of the
    // account its tasks run as (DESIGN 1585)
    SGCL_API expected<string, error> home_dir() noexcept;

    namespace detail {
        SGCL_API expected<string, error> xdg_home(const char* variable, const char* fallback, const char* op) noexcept;
    }

    namespace detail {
        // The home joined with a relative path, as path::join gives it: one
        // string made when $HOME is set and the joined path is clean (the
        // join's pieces made and cleaned otherwise); `sub_clean`: the caller
        // knows the relative path is clean
        // A relative path that stays clean put under a clean directory: clean,
        // and no "." or ".." at its start
        SGCL_API bool clean_below(std::string_view p) noexcept;

        SGCL_API expected<string, error> home_joined(std::string_view sub, const char* op, bool sub_clean = false) noexcept;
    }

    SGCL_API expected<string, error> cache_dir() noexcept;

    SGCL_API expected<string, error> config_dir() noexcept;

    SGCL_INLINE_HOT string temp_dir() noexcept {
        return detail::temp_root();
    }

    namespace detail {
#if defined(__APPLE__)
        // sysdir(3) under names of its own, asm-labelled (the rule for
        // platform headers); tests/io/known_dirs_platform.cpp holds them
        // against <sysdir.h> (macOS 26.5 SDK)
        namespace sysdir {
            inline constexpr unsigned Documents = 9;            // SYSDIR_DIRECTORY_DOCUMENT
            inline constexpr unsigned Desktop = 12;             // SYSDIR_DIRECTORY_DESKTOP
            inline constexpr unsigned Caches = 13;              // SYSDIR_DIRECTORY_CACHES
            inline constexpr unsigned ApplicationSupport = 14;  // SYSDIR_DIRECTORY_APPLICATION_SUPPORT
            inline constexpr unsigned Downloads = 15;           // SYSDIR_DIRECTORY_DOWNLOADS
            inline constexpr unsigned Pictures = 19;            // SYSDIR_DIRECTORY_PICTURES
            inline constexpr unsigned UserDomain = 1;           // SYSDIR_DOMAIN_MASK_USER

            extern "C" {
                unsigned sgcl_sysdir_start_search_path_enumeration(unsigned directory, unsigned domains) noexcept __asm__("_sysdir_start_search_path_enumeration");
                unsigned sgcl_sysdir_get_next_search_path_enumeration(unsigned state, char* path) noexcept __asm__("_sysdir_get_next_search_path_enumeration");
            }
        }

        // sysdir's answer for a kind of the user's domain, asked once: the
        // names are the system's own, fixed for the process ("~" stands for
        // the home, whatever it is at each call); a call costs ~300 ns
        struct SysdirAnswer {
            std::once_flag once;
            char path[1024 + 1] = {};   // PATH_MAX, as sysdir(3) asks
            bool clean_tail = false;    // what follows "~/" is a clean path
        };

        SGCL_API const SysdirAnswer& sysdir_answer(unsigned kind) noexcept;

        // The user's directory of the kind, as the system names it
        // (sysdir(3), the C form of NSSearchPathForDirectoriesInDomains):
        // its first path in the user's domain, its "~" made the home
        SGCL_API expected<string, error> system_directory(unsigned kind, const char* op) noexcept;
#endif
    }

    namespace detail {
        // XDG: a variable's value when it is an absolute path (the base
        // directory specification ignores a relative one), else the home
        // joined with the fallback
        SGCL_API expected<string, error> xdg_home(const char* variable, const char* fallback, const char* op) noexcept;

        // A directory of the user's from the text of user-dirs.dirs
        // (xdg-user-dirs): a line `KEY="$HOME/path"` or `KEY="/path"`,
        // blank lines and `#` comments between, `\` escaping the next
        // character in the quotes; nullopt when the key is not there or its
        // value is neither form. A value of "$HOME/" alone, xdg-user-dirs'
        // way of disabling a directory, is the home
        SGCL_API optional<string> xdg_user_dir(std::string_view text, std::string_view key, std::string_view home) noexcept;

        // A directory of xdg-user-dirs: its line in user-dirs.dirs of the
        // configuration directory, else the home joined with the fallback
        SGCL_API expected<string, error> xdg_user_directory(const char* key, const char* fallback, const char* op) noexcept;
    }

    // The directories of the user's files the platform names, Qt's
    // QStandardPaths, Python's platformdirs: on macOS what the system says
    // (sysdir(3), NSSearchPathForDirectoriesInDomains' C form), elsewhere
    // the XDG base directory specification and xdg-user-dirs. data_dir: a
    // program's data the user keeps (~/Library/Application Support,
    // $XDG_DATA_HOME or ~/.local/share); state_dir: what a program keeps
    // between runs that is not worth a backup, logs and history (the same on
    // macOS, $XDG_STATE_HOME or ~/.local/state); runtime_dir: the user's own
    // place for sockets and other files of a running program, readable by
    // the user alone (macOS: the user's temporary directory,
    // confstr(_CS_DARWIN_USER_TEMP_DIR); Linux, and a run of sgcl::sim on
    // every platform: $XDG_RUNTIME_DIR, ENOENT when it is unset, as the
    // specification has no fallback); the documents,
    // downloads, desktop and pictures of the user (macOS: sysdir; Linux:
    // their line of user-dirs.dirs in the configuration directory, else
    // ~/Documents, ~/Downloads, ~/Desktop, ~/Pictures). Nothing is made: a
    // directory named may not exist yet
    SGCL_API expected<string, error> data_dir() noexcept;

    SGCL_API expected<string, error> state_dir() noexcept;

    SGCL_API expected<string, error> runtime_dir() noexcept;

    SGCL_API expected<string, error> documents_dir() noexcept;

    SGCL_API expected<string, error> downloads_dir() noexcept;

    SGCL_API expected<string, error> desktop_dir() noexcept;

    SGCL_API expected<string, error> pictures_dir() noexcept;

    // The running executable's path, symlinks resolved; the host's
    // name; the process id
    SGCL_API expected<string, error> executable() noexcept;

    SGCL_API expected<string, error> hostname() noexcept;

    SGCL_INLINE_HOT int pid() noexcept {
        return static_cast<int>(::getpid());
    }

    // The standard streams, io::stdin, io::stdout and io::stderr: three
    // objects, constant-initialized, each over a file of descriptor 0, 1
    // or 2 made the first time the stream is used and kept for the life
    // of the process, the descriptor never closed by it; a descriptor
    // that is non-blocking already is served by the reactor (but on
    // macOS a non-blocking FIFO or pipe, which goes to the pool, as
    // from_fd says: DESIGN 922), any other (a terminal, a redirected
    // file, a pipe from the shell) by the blocking pool, its flags left
    // as they are.
    //
    // <cstdio> defines stdin, stdout and stderr as macros (on macOS for
    // the variables __stdinp, __stdoutp, __stderrp; on glibc for
    // variables of the same names). The macros go, the framework's
    // streams take the names, and the C streams stay
    // reachable under the same names as references in the global
    // scope, so that code written for <stdio.h> compiles on. Where the
    // variable already carries the name (glibc), the #undef alone does
    // it. A unit with `using namespace sgcl::io` that writes a bare
    // `stderr` for the C stream finds both and must qualify one.
#if defined(stdin) && !defined(__GLIBC__)
}
namespace {
    FILE*& sgcl_c_stdin = stdin;
    FILE*& sgcl_c_stdout = stdout;
    FILE*& sgcl_c_stderr = stderr;
#undef stdin
#undef stdout
#undef stderr
    FILE*& stdin = sgcl_c_stdin;
    FILE*& stdout = sgcl_c_stdout;
    FILE*& stderr = sgcl_c_stderr;
}
namespace sgcl::inline v1::io {
#else
#undef stdin
#undef stdout
#undef stderr
#endif

    class standard_stream final
    : public mixin::reader<standard_stream>
    , public mixin::writer<standard_stream> {
    public:
        using families = sgcl::families<family::reader, family::writer>;

        using mixin::writer<standard_stream>::write;
        using mixin::writer<standard_stream>::async_write;

        SGCL_INLINE_HOT constexpr standard_stream(int fd, const char* name) noexcept
        : _fd(fd), _name(name) {
        }

        standard_stream(const standard_stream&) = delete;
        standard_stream& operator=(const standard_stream&) = delete;

        SGCL_API expected<size_t, error> read(span<byte> buffer);

        SGCL_API async::task<expected<size_t, error>> async_read(const slice<byte>& buffer) noexcept;

        SGCL_API expected<size_t, error> write(span<const byte> data);

        SGCL_API async::task<expected<size_t, error>> async_write(const slice<const byte>& data) noexcept;

        // The file over the descriptor, for what takes a file (a child's
        // standard stream shared with the program's: cmd.out = io::stdout.file())
        SGCL_API io::file file() const noexcept;

        SGCL_INLINE_HOT int fd() const noexcept {
            return _fd;
        }

        SGCL_INLINE_HOT bool is_terminal() const noexcept {
            return ::isatty(_fd) == 1;
        }

    private:
        friend struct detail::StreamDescriptor;

        // A descriptor of its own for a child process (io::command,
        // through detail::StreamDescriptor), the file's
        // (FileState::dup_for_child): its mode recorded there
        SGCL_API int dup_for_child() const noexcept;

        SGCL_API detail::FileState& _get() const noexcept;

        // Made once, on the first use, by whichever thread comes first;
        // never destroyed: a root whose cell outlives the static
        // destructors that may still write to the stream
        SGCL_API root_ptr<detail::FileState>& _held() const noexcept;

        int _fd;
        const char* _name;
        mutable std::atomic<root_ptr<detail::FileState>*> _file = {nullptr};
    };

    // its dup for a child reached by detail::StreamDescriptor (stream.h), never fd()
    static_assert(detail::StreamDescriptor::has_dup_for_child<standard_stream>);

    SGCL_API extern constinit standard_stream stdin;
    SGCL_API extern constinit standard_stream stdout;
    SGCL_API extern constinit standard_stream stderr;

    namespace detail {
        // The three live for the life of the process: a value made of one
        // (io::writer(io::stdout), io::copy(io::stdout, r)) needs no owner
        template<>
        inline constexpr bool ProcessLifetime<standard_stream> = true;
    }

    // Whether the descriptor is a terminal
    SGCL_INLINE_HOT bool is_terminal(int fd) noexcept {
        return ::isatty(fd) == 1;
    }

    // Ends the process with the code now: the C streams flushed, no
    // destructor run
    [[noreturn]] SGCL_API void exit(int code) noexcept;
}
