//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The temporary files of the tests, removed on every outcome (2026-10-16:
// runs had left ~62 000 entries, ~12 GB, in $TMPDIR). Every path a test
// writes under the temporary directory lies in this process's directory,
// temp_root(): one directory of the system's temporary one ($TMPDIR when it
// is set and not empty, else /tmp, as io::temp_dir() takes it; /tmp again,
// with a line on stderr, when no directory can be made there), made before
// main and removed with all it holds when the program ends (a static
// object's destructor, so after RUN_ALL_TESTS returns, whatever the tests'
// results). What a single test makes it removes itself through TempDir, so
// a long program does not hold the files of all its tests until its end.
// The directory is named to the program's children in the environment
// (SGCL_TEST_TEMP_ROOT): a child that is a test program too (a death
// test's child run again, a case program run by a test) works in its
// parent's directory, so that one ending through _Exit or abort() leaves
// nothing behind; a child of fork shares it as it is.
//
//     sgcl_test::TempDir dir("sgcl-copy");          // removed at the end of the scope
//     write(dir / "a.txt");
//     auto log = sgcl_test::scratch_dir("sgcl_tls") / "out.log";   // removed at exit
//     io::make_temp_dir(sgcl_test::temp_root_str(), "x-*");        // the API under test, below the root
//     auto guard = sgcl_test::TempDir::adopt(made.str());           // a directory made elsewhere
//
// Removal survives what tests leave behind: a directory without write or
// search permission is opened (its owner's bits added, links not followed)
// and the removal tried again. Only the process that made a directory
// removes it: a child of fork that returns through exit() leaves its
// parent's files alone. A program killed by a signal or ended by abort()
// (a crash) leaves its directory; its name carries the process id
// (sgcl-t<pid>-<random>, short: a unix socket's path in it must stay
// within 103 bytes on macOS, $TMPDIR itself taking 49).
#pragma once

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <filesystem>
#include <random>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#if defined(_WIN32)
#include <process.h>
#else
#include <unistd.h>
#endif

namespace sgcl_test {
    namespace temp_detail {
        inline long process_id() noexcept {
#if defined(_WIN32)
            return long(_getpid());
#else
            return long(::getpid());
#endif
        }

        // The path as UTF-8 (sgcl's strings; on Windows a path's own
        // characters are wchar_t)
        inline std::string utf8(const std::filesystem::path& path) {
            const std::u8string s = path.u8string();
            return std::string(s.begin(), s.end());
        }

        // The name of a program's directory before its random part
        inline std::string root_prefix(long pid) {
            return "sgcl-t" + std::to_string(pid);
        }

        // Where the programs' directories are made, as io::temp_dir() and
        // gtest take it: TMPDIR when it is set and not empty, else /tmp
        // (Windows: the system's), absolute, so that a relative TMPDIR does
        // not move with the working directory
        inline std::filesystem::path system_temp_parent() {
            std::error_code ec;
#if defined(_WIN32)
            std::filesystem::path parent = std::filesystem::temp_directory_path(ec);
            if (ec) {
                parent = ".";
            }
#else
            const char* t = std::getenv("TMPDIR");
            std::filesystem::path parent = t && *t ? t : "/tmp";
#endif
            std::filesystem::path absolute = std::filesystem::absolute(parent, ec);
            return ec ? parent : absolute;
        }

        // A new directory `prefix-<random>` in parent, owner-only; throws
        // std::filesystem::filesystem_error when none can be made
        inline std::filesystem::path make_unique(const std::filesystem::path& parent, std::string_view prefix) {
            static constexpr char alphabet[] = "abcdefghijklmnopqrstuvwxyz0123456789";
            thread_local std::mt19937_64 random(std::random_device{}() ^ (uint64_t(process_id()) << 32));
            std::error_code ec;
            for (int attempt = 0; attempt < 100; ++attempt) {
                std::string name(prefix);
                name += '-';
                for (int i = 0; i < 6; ++i) {
                    name += alphabet[random() % (sizeof(alphabet) - 1)];
                }
                auto path = parent / name;
                if (std::filesystem::create_directory(path, ec)) {
                    std::filesystem::permissions(path, std::filesystem::perms::owner_all, std::filesystem::perm_options::replace, ec);
                    return path;
                }
                if (ec) {
                    break;
                }
            }
            throw std::filesystem::filesystem_error("sgcl_test::TempDir", parent,
                                                    ec ? ec : std::make_error_code(std::errc::file_exists));
        }
    }

    // Removes path and all under it; errors are ignored. A directory a test
    // left without write or search permission gets its owner's bits back
    // (top down, an explicit stack, symbolic links never followed) and the
    // removal is tried again.
    inline void remove_tree(const std::filesystem::path& path) noexcept {
        namespace fs = std::filesystem;
        std::error_code ec;
        fs::remove_all(path, ec);
        if (!ec) {
            return;
        }
        std::vector<fs::path> stack{path};
        while (!stack.empty()) {
            fs::path p = std::move(stack.back());
            stack.pop_back();
            if (!fs::is_directory(fs::symlink_status(p, ec))) {
                continue;
            }
            fs::permissions(p, fs::perms::owner_all, fs::perm_options::add, ec);
            for (fs::directory_iterator it(p, ec), end; !ec && it != end; it.increment(ec)) {
                stack.push_back(it->path());
            }
            ec.clear();
        }
        fs::remove_all(path, ec);
    }

    // A directory of its own, removed with all it holds when the object is
    // destroyed (the end of a test's scope, a fixture's teardown, an
    // exception or a failed ASSERT unwinding past it)
    class TempDir {
    public:
        // `prefix-<random>` in this process's directory
        explicit TempDir(std::string_view prefix = "sgcl");

        // `prefix-<random>` in parent (the system's temporary directory for
        // a short path: a socket's path is at most 103 bytes on macOS)
        TempDir(std::string_view prefix, const std::filesystem::path& parent)
        : _path(temp_detail::make_unique(parent, prefix))
        , _text(temp_detail::utf8(_path))
        , _owner(temp_detail::process_id()) {
        }

        // Takes over a directory made elsewhere (io::make_temp_dir under
        // test): removed as one this object made
        static TempDir adopt(std::filesystem::path path) {
            return TempDir(std::move(path), Adopt{});
        }

        TempDir(const TempDir&) = delete;
        TempDir& operator=(const TempDir&) = delete;

        TempDir(TempDir&& other) noexcept
        : _path(std::exchange(other._path, {}))
        , _text(std::exchange(other._text, {}))
        , _owner(other._owner) {
        }

        TempDir& operator=(TempDir&& other) noexcept {
            if (this != &other) {
                remove();
                _path = std::exchange(other._path, {});
                _text = std::exchange(other._text, {});
                _owner = other._owner;
            }
            return *this;
        }

        ~TempDir() {
            remove();
        }

        const std::filesystem::path& path() const noexcept {
            return _path;
        }

        // Whether this process removes it (false: borrowed, moved from)
        bool owned() const noexcept {
            return !_path.empty() && _owner == temp_detail::process_id();
        }

        // The path as UTF-8
        const std::string& str() const noexcept {
            return _text;
        }

        // The same as a const char*: what sgcl::string (io's paths) is made of
        const char* c_str() const noexcept {
            return _text.c_str();
        }

        std::filesystem::path operator/(const std::filesystem::path& name) const {
            return _path / name;
        }

        // A directory another process owns (the parent's, inherited):
        // never removed by this object
        static TempDir borrow(std::filesystem::path path) {
            TempDir d(std::move(path), Adopt{});
            d._owner = 0;
            return d;
        }

    private:
        struct Adopt {};

        TempDir(std::filesystem::path path, Adopt)
        : _path(std::move(path))
        , _text(temp_detail::utf8(_path))
        , _owner(temp_detail::process_id()) {
        }

        // A tree that stays (a child still writing in it, a file the
        // system will not let go) is said once on stderr: unnoticed, such
        // trees are how the temporary directory filled up
        void remove() noexcept {
            if (!_path.empty() && _owner == temp_detail::process_id()) {
                remove_tree(_path);
                std::error_code ec;
                if (std::filesystem::exists(std::filesystem::symlink_status(_path, ec))) {
                    std::fprintf(stderr, "sgcl_test: %s could not be removed\n", _text.c_str());
                }
            }
            _path.clear();
            _text.clear();
        }

        std::filesystem::path _path;
        std::string _text;   // _path as UTF-8
        long _owner = 0;
    };

    // This process's directory: the parent's when SGCL_TEST_TEMP_ROOT names
    // one that exists, else a new one in the system's temporary directory,
    // named to the children and removed when the program ends
    inline const TempDir& process_temp_dir() {
        static const TempDir root = [] {
            if (const char* inherited = std::getenv("SGCL_TEST_TEMP_ROOT")) {
                std::error_code ec;
                if (*inherited && std::filesystem::is_directory(inherited, ec)) {
                    return TempDir::borrow(inherited);
                }
            }
            const std::string prefix = temp_detail::root_prefix(temp_detail::process_id());
            const std::filesystem::path parent = temp_detail::system_temp_parent();
            TempDir made = [&] {
                try {
                    return TempDir(prefix, parent);
                } catch (const std::exception& e) {
                    // one line naming the cause, then the fallback or a clear end:
                    // never an exception out of a static initializer
                    std::fprintf(stderr, "sgcl_test: no directory can be made in %s (TMPDIR): %s\n",
                                 temp_detail::utf8(parent).c_str(), e.what());
                }
#if !defined(_WIN32)
                if (parent != "/tmp") {
                    try {
                        TempDir fallback(prefix, "/tmp");
                        std::fprintf(stderr, "sgcl_test: the tests' temporary files go to %s\n", fallback.c_str());
                        return fallback;
                    } catch (const std::exception& e) {
                        std::fprintf(stderr, "sgcl_test: nor in /tmp: %s\n", e.what());
                    }
                }
#endif
                std::fprintf(stderr, "sgcl_test: no temporary directory for the tests; set TMPDIR to a writable directory\n");
                std::fflush(stderr);
                std::_Exit(2);
            }();
#if defined(_WIN32)
            (void)_putenv_s("SGCL_TEST_TEMP_ROOT", made.c_str());
#else
            (void)::setenv("SGCL_TEST_TEMP_ROOT", made.c_str(), 1);
#endif
            return made;
        }();
        return root;
    }

    namespace temp_detail {
        // Made before main, while the program has one thread (setenv), and
        // before any fork: a death test's child shares it
        inline const TempDir& eager_root = process_temp_dir();
    }

    inline const std::filesystem::path& temp_root() {
        return process_temp_dir().path();
    }

    // The same as a const char* (sgcl::string converts from it)
    inline const char* temp_root_str() {
        return process_temp_dir().c_str();
    }

    inline TempDir::TempDir(std::string_view prefix)
    : TempDir(prefix, temp_root()) {
    }

    // A new directory `prefix_<n>` of temp_root(), kept until the program
    // ends: for helpers that hand out paths outliving their own scope (a
    // child's log, an oracle built once). Always one no one had: a death
    // test's child counts from 0 in its parent's directory too
    inline std::filesystem::path scratch_dir(std::string_view prefix) {
        static std::atomic<uint64_t> next{0};
        for (;;) {
            auto path = temp_root() / (std::string(prefix) + "_" + std::to_string(next.fetch_add(1, std::memory_order_relaxed)));
            if (std::filesystem::create_directory(path)) {
                return path;
            }
        }
    }
}
