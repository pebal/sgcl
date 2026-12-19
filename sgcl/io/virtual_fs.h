//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/family.h>
#include <sgcl/core/root_ptr.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/unique_ptr.h>
#include <sgcl/io/detail/bind.h>
#include <sgcl/io/detail/bytes.h>
#include <sgcl/io/error.h>
#include <sgcl/io/family.h>
#include <sgcl/io/fs.h>
#include <sgcl/io/fs_file.h>
#include <sgcl/io/reader.h>
#include <sgcl/io/stream.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/decision.h>
#include <sgcl/core/function.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/sorted_map.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>

#include <atomic>
#include <chrono>
#include <concepts>
#include <cstdint>
#include <cstdlib>
#include <mutex>
#include <string_view>
#include <system_error>
#include <type_traits>
#include <utility>

namespace sgcl::inline v1::io {
    // A file system as a value, Go's io/fs.FS: whatever has the methods
    // of req::file_system — a directory of the disk confined to it
    // (dir_fs), a tree in memory (memory_fs), files compiled into the
    // program (embedded_fs), a part of another (sub), one over another
    // (overlay), or a type of the program's or another module's (a zip
    // archive: compress gives its reader the methods, and io::fs(archive)
    // is the archive as a file system) — held as Go holds an interface
    // value: a tracked_ptr of what keeps it, a pointer to it, a table of
    // its methods; nothing virtual.
    //
    // A name in a file system is Go's fs.ValidPath: elements separated by
    // "/", none of them empty, "." or "..", no "/" at either end; "." is
    // the root. A name that is none is errc::invalid_path, checked here
    // once per call, so that an implementation never sees one: a name from
    // a request (an URL's path, an archive's entry) cannot leave the tree.
    // A valid name longer than the system's PATH_MAX allows (1023 bytes on
    // macOS, 4095 on Linux) or with an element over 255 bytes (NAME_MAX)
    // is ENAMETOOLONG, refused there too, before any system call or
    // lookup: every tree takes the names the disk's would.
    // A file system without a writing method refuses writes with EROFS.
    // A name is taken as a string_view, read for the call (looked up,
    // joined under a root, copied into a key or an error): any text with a
    // view passes as it lies; what a tree keeps as it is given — sub's
    // directory, symlink's target, open_file's name (the fs_file's, for its
    // errors) — is a const string& (DESIGN 976)
    class fs;

    // The parts of a file compiled into the program by sgcl_embed_files
    // (CMake), for embedded_fs: its name in the tree and its bytes
    struct embedded_file {
        const char* name;
        const unsigned char* data;
        size_t size;
    };

    namespace detail {
        template<>
        inline constexpr bool IsValue<io::fs> = true;

        // Go's fs.ValidPath
        SGCL_API bool valid_fs_name(std::string_view name) noexcept;

        // The library's look into an fs (src/io/fs_server.cpp: its own
        // trees told apart by their tables, their walkers, strict views)
        struct FsAccess;

        // A name joined to a directory of the tree: "." is the root. An
        // entry's name under the directory a listing was asked for (the
        // entry's string itself under the root), and a name under a kept
        // directory (sub's: the directory itself for ".")
        SGCL_API string fs_join(string_view dir, const string& name) noexcept;

        SGCL_API string fs_under(const string& dir, string_view name) noexcept;

        // The error of a call on a name: a string of the name made on the
        // failure path alone
        SGCL_INLINE_HOT unexpected<error> fs_fail(std::errc e, const char* op, string_view name) noexcept {
            return fail(error(std::make_error_code(e), op, string(name)));
        }

        struct FsTable {
            expected<file_info, error> (*stat)(void* object, string_view name);
            expected<vector<directory_entry>, error> (*read_dir)(void* object, string_view name);
            expected<vector<byte>, error> (*read_file)(void* object, string_view name);
            expected<io::reader, error> (*open)(void* object, string_view name);
            expected<void, error> (*write_file)(void* object, string_view name, const slice<const byte>& data);
            expected<void, error> (*mkdir)(void* object, string_view name);
            expected<void, error> (*remove)(void* object, string_view name);
            expected<void, error> (*rename)(void* object, string_view from, string_view to);
            // A directory made with its missing parents in one walk, where the
            // file system has it (memory_fs); null: fs::mkdir_all's loop of
            // stat and mkdir a prefix after another
            expected<void, error> (*mkdir_all)(void* object, string_view name);
            // The optional methods of a file server (DESIGN 625): each the
            // type's own where it has it, else what fs_table answers for
            // it (stat for lstat where the type has no links, the bytes of
            // read_file for a file opened to read, EROFS for a change,
            // ENOTSUP for space). resolve null: fs::resolve's own walk
            // over lstat and read_link (has_links), or over the names'
            // text and a stat of the parent (a type without links)
            expected<string, error> (*resolve)(void* object, string_view path, bool follow_last);
            expected<file_info, error> (*lstat)(void* object, string_view name);
            expected<string, error> (*read_link)(void* object, string_view name);
            expected<void, error> (*symlink)(void* object, const string& target, string_view name);
            expected<void, error> (*link)(void* object, string_view existing, string_view name);
            expected<fs_file, error> (*open_file)(void* object, const string& name, const open_mode& m);
            expected<void, error> (*set_info)(void* object, string_view name, const info_change& c, bool follow_last);
            expected<void, error> (*rename_replace)(void* object, string_view from, string_view to, bool replace);
            expected<disk_space, error> (*space)(void* object, string_view name);
            expected<void, error> (*mkdir_mode)(void* object, string_view name, permissions p);
            // What the tree holds of the system let go of (DESIGN 997): the
            // type's own close() where it has one; null for a tree that
            // holds nothing (fs::close does nothing there)
            expected<void, error> (*close)(void* object);
            bool has_links;
        };

        // A file of a file system without open_file, opened to read: its
        // bytes (read_file's) behind an fs_file; a change refused (EROFS)
        SGCL_API expected<fs_file, error> fs_file_of_bytes(expected<vector<byte>, error> bytes, const string& name, const open_mode& m);

        template<class T>
        struct MkdirAll {
            static constexpr expected<void, error> (*value)(void*, string_view) = nullptr;
        };

        template<class T>
            requires requires(const T& t, string_view n) { { t.mkdir_all(n) } -> std::same_as<expected<void, error>>; }
        struct MkdirAll<T> {
            static constexpr expected<void, error> (*value)(void*, string_view) = [](void* o, string_view n) {
                return static_cast<const T*>(o)->mkdir_all(n);
            };
        };

        template<class T>
        struct CloseEntry {
            static constexpr expected<void, error> (*value)(void*) = nullptr;
        };

        template<class T>
            requires requires(const T& t) { { t.close() } -> std::same_as<expected<void, error>>; }
        struct CloseEntry<T> {
            static constexpr expected<void, error> (*value)(void*) = [](void* o) {
                return static_cast<const T*>(o)->close();
            };
        };

        // As MkdirAll: a specialization rather than a function's if constexpr
        // (clang's AST dump, which header_budget's inline rule reads, crashes
        // on an unsatisfied requires-expression with parameters in one)
        template<class T>
        struct ResolveEntry {
            static constexpr expected<string, error> (*value)(void*, string_view, bool) = nullptr;
        };

        template<class T>
            requires requires(const T& t, string_view n) { { t.resolve(n, true) } -> std::same_as<expected<string, error>>; }
        struct ResolveEntry<T> {
            static constexpr expected<string, error> (*value)(void*, string_view, bool) = [](void* o, string_view p, bool follow) {
                return static_cast<const T*>(o)->resolve(p, follow);
            };
        };

        // An optional method in its form before DESIGN 976, a name taken as
        // `const string&`: callable with a string, not with a view, so the
        // table's entry would never call it (a write would be EROFS, a link
        // read as none, without a word). A class with one is refused by
        // io::fs's constructors, the concept naming the method (RULES §5,
        // "Nothing silent"); the kept texts (symlink's target, open_file's
        // name) stay `const string&` and are no old form
        template<class T>
        concept FsOldOpen = requires(const T& t, const string& s) { t.open(s); } && !requires(const T& t, string_view v) { t.open(v); };

        template<class T>
        concept FsOldWriteFile = requires(const T& t, const string& s, const slice<const byte>& d) { t.write_file(s, d); } &&
                                 !requires(const T& t, string_view v, const slice<const byte>& d) { t.write_file(v, d); };

        template<class T>
        concept FsOldMkdir = (requires(const T& t, const string& s) { t.mkdir(s); } && !requires(const T& t, string_view v) { t.mkdir(v); }) ||
                             (requires(const T& t, const string& s, permissions p) { t.mkdir(s, p); } &&
                              !requires(const T& t, string_view v, permissions p) { t.mkdir(v, p); });

        template<class T>
        concept FsOldMkdirAll = requires(const T& t, const string& s) { t.mkdir_all(s); } && !requires(const T& t, string_view v) { t.mkdir_all(v); };

        template<class T>
        concept FsOldRemove = requires(const T& t, const string& s) { t.remove(s); } && !requires(const T& t, string_view v) { t.remove(v); };

        template<class T>
        concept FsOldRename = (requires(const T& t, const string& s) { t.rename(s, s); } && !requires(const T& t, string_view v) { t.rename(v, v); }) ||
                              (requires(const T& t, const string& s, bool r) { t.rename(s, s, r); } &&
                               !requires(const T& t, string_view v, bool r) { t.rename(v, v, r); });

        template<class T>
        concept FsOldResolve = requires(const T& t, const string& s) { t.resolve(s, true); } && !requires(const T& t, string_view v) { t.resolve(v, true); };

        template<class T>
        concept FsOldLstat = requires(const T& t, const string& s) { t.lstat(s); } && !requires(const T& t, string_view v) { t.lstat(v); };

        template<class T>
        concept FsOldReadLink = requires(const T& t, const string& s) { t.read_link(s); } && !requires(const T& t, string_view v) { t.read_link(v); };

        template<class T>
        concept FsOldSymlink = requires(const T& t, const string& s) { t.symlink(s, s); } && !requires(const T& t, const string& s, string_view v) { t.symlink(s, v); };

        template<class T>
        concept FsOldLink = requires(const T& t, const string& s) { t.link(s, s); } && !requires(const T& t, string_view v) { t.link(v, v); };

        template<class T>
        concept FsOldSetInfo = requires(const T& t, const string& s, const info_change& c) { t.set_info(s, c, true); } &&
                               !requires(const T& t, string_view v, const info_change& c) { t.set_info(v, c, true); };

        template<class T>
        concept FsOldSpace = requires(const T& t, const string& s) { t.space(s); } && !requires(const T& t, string_view v) { t.space(v); };

        // A close() the table would not call (CloseEntry takes only
        // `expected<void, error> close() const`): of another result, or
        // mutable alone. Its tree would never be closed and the value's
        // close() answer success, in silence; refused instead (DESIGN 1034)
        template<class T>
        concept FsOtherClose = (requires(T& t) { t.close(); } || requires(const T& t) { t.close(); }) &&
                               !requires(const T& t) { { t.close() } -> std::same_as<expected<void, error>>; };

        template<class T>
        concept FsCurrentForms = !FsOldOpen<T> && !FsOldWriteFile<T> && !FsOldMkdir<T> && !FsOldMkdirAll<T> && !FsOldRemove<T> &&
                                 !FsOldRename<T> && !FsOldResolve<T> && !FsOldLstat<T> && !FsOldReadLink<T> && !FsOldSymlink<T> &&
                                 !FsOldLink<T> && !FsOldSetInfo<T> && !FsOldSpace<T> && !FsOtherClose<T>;

        template<class T>
        const FsTable& fs_table() noexcept {
            static constexpr FsTable table{
                [](void* o, string_view n) { return static_cast<const T*>(o)->stat(n); },
                [](void* o, string_view n) { return static_cast<const T*>(o)->read_dir(n); },
                [](void* o, string_view n) { return static_cast<const T*>(o)->read_file(n); },
                [](void* o, string_view n) -> expected<io::reader, error> {
                    const T& t = *static_cast<const T*>(o);
                    if constexpr (requires { { t.open(n) } -> std::same_as<expected<io::reader, error>>; }) {
                        return t.open(n);
                    } else {
                        auto bytes = t.read_file(n);
                        if (!bytes) {
                            return fail(bytes);
                        }
                        return io::reader(io::buffer(slice<const byte>(*bytes)));
                    }
                },
                [](void* o, string_view n, const slice<const byte>& d) -> expected<void, error> {
                    const T& t = *static_cast<const T*>(o);
                    if constexpr (requires { { t.write_file(n, d) } -> std::same_as<expected<void, error>>; }) {
                        return t.write_file(n, d);
                    } else {
                        return fs_fail(std::errc::read_only_file_system, "write_file", n);
                    }
                },
                [](void* o, string_view n) -> expected<void, error> {
                    const T& t = *static_cast<const T*>(o);
                    if constexpr (requires { { t.mkdir(n) } -> std::same_as<expected<void, error>>; }) {
                        return t.mkdir(n);
                    } else {
                        return fs_fail(std::errc::read_only_file_system, "mkdir", n);
                    }
                },
                [](void* o, string_view n) -> expected<void, error> {
                    const T& t = *static_cast<const T*>(o);
                    if constexpr (requires { { t.remove(n) } -> std::same_as<expected<void, error>>; }) {
                        return t.remove(n);
                    } else {
                        return fs_fail(std::errc::read_only_file_system, "remove", n);
                    }
                },
                [](void* o, string_view a, string_view b) -> expected<void, error> {
                    const T& t = *static_cast<const T*>(o);
                    if constexpr (requires { { t.rename(a, b) } -> std::same_as<expected<void, error>>; }) {
                        return t.rename(a, b);
                    } else {
                        return fs_fail(std::errc::read_only_file_system, "rename", a);
                    }
                },
                MkdirAll<T>::value,
                ResolveEntry<T>::value,
                [](void* o, string_view n) -> expected<file_info, error> {
                    const T& t = *static_cast<const T*>(o);
                    if constexpr (requires { { t.lstat(n) } -> std::same_as<expected<file_info, error>>; }) {
                        return t.lstat(n);
                    } else {
                        return t.stat(n);   // no links: the name itself
                    }
                },
                [](void* o, string_view n) -> expected<string, error> {
                    const T& t = *static_cast<const T*>(o);
                    if constexpr (requires { { t.read_link(n) } -> std::same_as<expected<string, error>>; }) {
                        return t.read_link(n);
                    } else {
                        auto s = t.stat(n);
                        return s ? fs_fail(std::errc::invalid_argument, "read_link", n) : fail(s);   // no links: none is one
                    }
                },
                [](void* o, const string& a, string_view n) -> expected<void, error> {
                    const T& t = *static_cast<const T*>(o);
                    if constexpr (requires { { t.symlink(a, n) } -> std::same_as<expected<void, error>>; }) {
                        return t.symlink(a, n);
                    } else {
                        return fs_fail(std::errc::read_only_file_system, "symlink", n);
                    }
                },
                [](void* o, string_view a, string_view n) -> expected<void, error> {
                    const T& t = *static_cast<const T*>(o);
                    if constexpr (requires { { t.link(a, n) } -> std::same_as<expected<void, error>>; }) {
                        return t.link(a, n);
                    } else {
                        return fs_fail(std::errc::read_only_file_system, "link", n);
                    }
                },
                [](void* o, const string& n, const open_mode& m) -> expected<fs_file, error> {
                    const T& t = *static_cast<const T*>(o);
                    if constexpr (requires { { t.open_file(n, m) } -> std::same_as<expected<fs_file, error>>; }) {
                        return t.open_file(n, m);
                    } else {
                        if (m.write || m.create || m.truncate || m.append) {
                            return fs_fail(std::errc::read_only_file_system, "open_file", n);
                        }
                        return fs_file_of_bytes(t.read_file(n), n, m);
                    }
                },
                [](void* o, string_view n, const info_change& c, bool follow) -> expected<void, error> {
                    const T& t = *static_cast<const T*>(o);
                    if constexpr (requires { { t.set_info(n, c, follow) } -> std::same_as<expected<void, error>>; }) {
                        return t.set_info(n, c, follow);
                    } else {
                        return fs_fail(std::errc::read_only_file_system, "set_info", n);
                    }
                },
                [](void* o, string_view a, string_view b, bool replace) -> expected<void, error> {
                    const T& t = *static_cast<const T*>(o);
                    if constexpr (requires { { t.rename(a, b, replace) } -> std::same_as<expected<void, error>>; }) {
                        return t.rename(a, b, replace);
                    } else if constexpr (requires { { t.rename(a, b) } -> std::same_as<expected<void, error>>; }) {
                        if (!replace && t.stat(b)) {
                            return fs_fail(std::errc::file_exists, "rename", b);
                        }
                        return t.rename(a, b);
                    } else {
                        return fs_fail(std::errc::read_only_file_system, "rename", a);
                    }
                },
                [](void* o, string_view n) -> expected<disk_space, error> {
                    const T& t = *static_cast<const T*>(o);
                    if constexpr (requires { { t.space(n) } -> std::same_as<expected<disk_space, error>>; }) {
                        return t.space(n);
                    } else {
                        return fs_fail(std::errc::not_supported, "space", n);
                    }
                },
                [](void* o, string_view n, permissions p) -> expected<void, error> {
                    const T& t = *static_cast<const T*>(o);
                    if constexpr (requires { { t.mkdir(n, p) } -> std::same_as<expected<void, error>>; }) {
                        return t.mkdir(n, p);
                    } else if constexpr (requires { { t.mkdir(n) } -> std::same_as<expected<void, error>>; }) {
                        (void)p;   // a file system without modes
                        return t.mkdir(n);
                    } else {
                        return fs_fail(std::errc::read_only_file_system, "mkdir", n);
                    }
                },
                CloseEntry<T>::value,
                requires(const T& t, string_view n) {
                    { t.lstat(n) } -> std::same_as<expected<file_info, error>>;
                    { t.read_link(n) } -> std::same_as<expected<string, error>>;
                }};
            return table;
        }

        // The table of no file system: every call fails with EBADF (the
        // library's own walks over a table; fs's methods throw first, its
        // logic_error, DESIGN 781). Defined in the library (src/io/virtual_fs.cpp), one per process:
        // operator bool tells an empty fs by its address, and an inline
        // constant would be a copy per image when the library is shared
        SGCL_API extern const FsTable EmptyFsTable;
    }

    class fs {
    public:
        using families = sgcl::families<family::file_system>;

        // No file system: operator bool is false and == compares; every
        // other call throws std::logic_error (DESIGN 781)
        fs() noexcept = default;
        fs(const fs&) noexcept = default;
        fs(fs&&) noexcept = default;
        fs& operator=(const fs&) noexcept = default;
        fs& operator=(fs&&) noexcept = default;

        // Any file system that declares the family (family.h): one given
        // by tracked_ptr or root_ptr held by it, a unique_ptr from
        // make_tracked given as a temporary taken over, a temporary copied
        // into a managed object of its own. An lvalue of a plain object
        // does not bind: a file system of the program's is made with
        // make_tracked and passed as a tracked_ptr (DESIGN 734 point 5)
        template<class T>
        requires detail::Lists<T> && req::declares<T, family::file_system> && detail::FsCurrentForms<std::remove_cv_t<T>>
        SGCL_INLINE_HOT fs(const tracked_ptr<T>& p) noexcept
        : fs(detail::bind(p), &detail::fs_table<std::remove_cv_t<T>>()) {
        }

        template<class T>
        requires detail::Lists<T> && req::declares<T, family::file_system> && detail::FsCurrentForms<std::remove_cv_t<T>>
        SGCL_INLINE_HOT fs(const root_ptr<T>& p) noexcept
        : fs(detail::bind(p), &detail::fs_table<std::remove_cv_t<T>>()) {
        }

        template<class T>
        requires detail::Lists<T> && req::declares<T, family::file_system> && detail::FsCurrentForms<std::remove_cv_t<T>>
        SGCL_INLINE_HOT fs(sgcl::unique_ptr<T>&& u) noexcept
        : fs(detail::bind(std::move(u)), &detail::fs_table<std::remove_cv_t<T>>()) {
        }

        template<class T>
        requires detail::Temporary<T> && detail::Lists<T> && req::declares<T, family::file_system> && detail::FsCurrentForms<detail::Plain<T>>
        SGCL_INLINE_HOT fs(T&& impl) noexcept(detail::nothrow_bind<T>())
        : fs(detail::bind_temporary(std::forward<T>(impl)), &detail::fs_table<detail::Plain<T>>()) {
        }

        template<class T>
        requires detail::PlainLvalue<T&> && detail::Lists<T> && req::declares<T, family::file_system>
        fs(T&) = delete;

        // A dead slot or frame roots nothing (RULES 3.5)
        SGCL_INLINE_HOT ~fs() {
            *const_cast<void* volatile*>(&_object) = nullptr;
        }

        // What the tree says of a name: its size, its type, its mode, its time
        SGCL_API expected<file_info, error> stat(string_view name) const;

        // Whether something is at the name
        SGCL_INLINE_HOT bool exists(string_view name) const {
            return bool(stat(name));
        }

        // The entries of a directory, sorted by name; an entry's path is
        // its name in the tree
        SGCL_API expected<vector<directory_entry>, error> read_dir(string_view name) const;

        // A whole file as bytes, as text
        SGCL_API expected<vector<byte>, error> read_file(string_view name) const;

        SGCL_API expected<string, error> read_text(string_view name) const;

        // A file as a reader, read as it is needed (a file of the disk, a
        // slice of an embedded one), its size from stat
        [[nodiscard]] SGCL_API expected<io::reader, error> open(string_view name) const;

        // A whole file written, made or replaced; EROFS where the file
        // system takes no writes
        SGCL_API expected<void, error> write_file(string_view name, const slice<const byte>& data) const;

        expected<void, error> write_file(string_view name, const string& text) const {
            return write_file(name, detail::bytes_of(text));
        }

        // A text slice is written as it is; any other text (a literal, a
        // std::string_view, a std::string) has no owner a slice could hold
        // (DESIGN 825) and is copied into a string first
        template<sgcl::detail::TextArgument T>
        expected<void, error> write_file(string_view name, const T& text) const {
            if constexpr (std::is_same_v<T, string_slice>) {
                return write_file(name, slice<const byte>(text));
            } else {
                return write_file(name, detail::bytes_of(string(text)));
            }
        }

        // A directory made, with these permissions (the process's umask
        // applies on the disk; a file system without modes ignores them);
        // mkdir_all with its missing parents
        SGCL_API expected<void, error> mkdir(string_view name, permissions p = permissions(0755)) const;

        SGCL_API expected<void, error> mkdir_all(string_view name) const;

        // A file or an empty directory removed
        SGCL_API expected<void, error> remove(string_view name) const;

        // A name moved, replacing what is at the new one
        SGCL_API expected<void, error> rename(string_view from, string_view to) const;

        // The tree under a directory as a file system of its own (Go's
        // fs.Sub): its names are under `dir`, and none reaches above it
        SGCL_API fs sub(const string& dir) const;

        // --- what a file server needs (SFTP, WebDAV; DESIGN 625). A file
        // system without one of these answers ENOTSUP for metadata it
        // lacks, EROFS for a change; one without links has none to read

        // The path as the tree reads it: "/" or "" is the root, "." and
        // ".." allowed (".." stops at the root), every symbolic link
        // followed within the tree — an absolute target from the tree's
        // root, a relative one from the link's directory, at most 40 — and
        // the last element too when follow_last; the result a valid name
        // (a last element that is not there is named: a name to make).
        // ELOOP past 40 links or past twice the components a name may
        // have walked in all (".." and the links' targets counted: links
        // cannot make a walk repeat a deep chain), ENOENT for a missing directory on the way,
        // ENOTDIR, ENAMETOOLONG for a path longer than a name may be (see
        // above: 1023 bytes on macOS, 4095 on Linux) or one that links
        // lengthen past it, or an element over 255 bytes (refused before
        // any look), EINVAL for a NUL. One walk of the tree,
        // O(the path's length): system calls on a dir_fs (on macOS one for
        // a path without "." or ".." and with no link on its way, one for each run
        // of directories between links and "..", ~10 to find a link in
        // one), lookups of nodes
        // on a memory_fs, the base's walk below sub and overlay; a
        // mapped_fs maps the path once (see mapped_fs). A file system of the
        // program's with links is walked by names (lstat and read_link of
        // each prefix): at most 256 KiB of names joined a walk, ENAMETOOLONG
        // past it (about 500 levels of one-byte names)
        SGCL_API expected<string, error> resolve(string_view path, bool follow_last = true) const;

        // What the tree says of the name itself: a link's own, not its target's
        SGCL_API expected<file_info, error> lstat(string_view name) const;

        // A link's target as it is stored; EINVAL for a name that is no link
        SGCL_API expected<string, error> read_link(string_view name) const;

        // A link made at name; its target stored as given (followed within
        // the tree by resolve, never outside it); ENAMETOOLONG for a target
        // longer than a name may be
        SGCL_API expected<void, error> symlink(const string& target, string_view name) const;

        // A second name of a file (a hard link); EPERM for a directory or a link
        SGCL_API expected<void, error> link(string_view existing, string_view name) const;

        // A file opened by handle, its last element never followed out of
        // the tree; EISDIR for a directory, EPERM for what is no regular file
        [[nodiscard]] SGCL_API expected<fs_file, error> open_file(const string& name, const open_mode& m = {}) const;

        // The fields given changed, on the name's target, or on the name
        // itself when follow_last is false
        SGCL_API expected<void, error> set_info(string_view name, const info_change& c, bool follow_last = true) const;

        // A name moved; replace false: EEXIST when the new one is taken
        SGCL_API expected<void, error> rename(string_view from, string_view to, bool replace) const;

        // The space of the file system the name is on
        SGCL_API expected<disk_space, error> space(string_view name) const;

        // What the tree holds of the system let go of, at once (RULES
        // 3.13): a dir_fs's root descriptor, at the end of the calls in
        // progress on it; a sub, an overlay or a mapped_fs closes the trees
        // it stands on; a tree that holds nothing (memory_fs, embedded_fs)
        // does nothing. A closed dir_fs answers every later call EBADF, as
        // a closed fs_file does; files opened before stay open. A second
        // close does nothing; the value stays as it was (operator bool, ==)
        SGCL_API expected<void, error> close() const;


        SGCL_INLINE_HOT explicit operator bool() const noexcept {
            return _table != &detail::EmptyFsTable;
        }

        // The same file system: the same object
        SGCL_INLINE_HOT friend bool operator==(const fs& a, const fs& b) noexcept {
            return a._object == b._object;
        }

    private:
        friend struct detail::FsAccess;

        // a null pointer makes an empty fs
        SGCL_INLINE_HOT fs(detail::Bound b, const detail::FsTable* table) noexcept
        : _owner(std::move(b.owner)), _object(b.object), _table(b.object ? table : &detail::EmptyFsTable) {
        }

        // The logic_error of an empty fs, at the call, before any name is
        // looked at (src/io: the first statement of every method)
        SGCL_INLINE_HOT void _check() const {
            if (_table == &detail::EmptyFsTable) [[unlikely]] {
                detail::used_empty_value("io::fs");
            }
        }

        SGCL_INLINE_HOT static unexpected<error> _invalid(const char* op, string_view name) noexcept {
            return detail::fail(error(errc::invalid_path, op, string(name)));
        }

        tracked_ptr<const void> _owner;
        void* _object = nullptr;
        const detail::FsTable* _table = &detail::EmptyFsTable;
    };

    namespace detail {
        // --- a directory of the disk ----------------------------------------

        // The disk under a directory. A valid name cannot leave it by its
        // text; a symbolic link could, so a path is resolved (realpath of
        // what of it exists) and refused with errc::insecure_path when it
        // ends outside the root's own resolved path, as Go's os.Root
        // refuses one. A name met by a link made between the check and the
        // call is the program's race, as everywhere the disk is shared
        // The root's descriptor, opened when the dir_fs is made: every name
        // is opened relative to it (no walk of the root's own path a call);
        // closed when the last copy of the dir_fs goes
        struct DirRoot {
            int fd = -1;
            // The calls in progress on fd, and above them two bits: closed
            // (fs::close) and released (fd closed). Whichever of the close
            // and the last call in progress finds none left releases the
            // descriptor: no call meets it closed, or reused, under it
            // (DESIGN 997)
            std::atomic<uint64_t> uses{0};

            DirRoot() noexcept = default;
            DirRoot(const DirRoot&) = delete;
            DirRoot& operator=(const DirRoot&) = delete;
            SGCL_API ~DirRoot();
        };

        struct DirFs {
        public:
            using families = sgcl::families<family::file_system>;

            string root;    // as given
            string real;    // the root resolved, at the construction
            tracked_ptr<DirRoot> at;
            // A file server's view (DESIGN 625; detail::strict_fs): no link
            // followed anywhere, on the way or at the end of a name a call
            // follows (errc::insecure_path), where the program's own calls
            // follow one within the root as os.Root does
            bool strict = false;

            // The path of a name, checked to stay under the root; its
            // last element itself not followed when `follow_last` is false
            SGCL_API expected<string, error> path_of(string_view name, const char* op, bool follow_last = true) const;

            SGCL_API expected<file_info, error> stat(string_view name) const;

            SGCL_API expected<vector<directory_entry>, error> read_dir(string_view name) const;

            // A file opened from the root's descriptor with no link
            // followed anywhere in its name (O_NOFOLLOW_ANY on macOS: one
            // call; elsewhere the descriptor walk with
            // O_NOFOLLOW); -1 with errno ELOOP when the name meets a link,
            // which path_of then resolves and checks (strict: refused)
            SGCL_API int open_unlinked(string_view name) const noexcept;

            SGCL_API expected<vector<byte>, error> read_file(string_view name) const;

            SGCL_API expected<io::reader, error> open(string_view name) const;

            // A file made or truncated for writing, its last element never
            // followed unchecked: with O_NOFOLLOW_ANY under the resolved root
            // when the name meets no link (as open_unlinked); else its
            // parent resolved and checked (path_of with follow_last false)
            // and the last element opened with O_NOFOLLOW. A last element
            // that is a link (ELOOP) is followed only to a file that exists
            // under the root: its whole path resolved (realpath, which a
            // dangling link fails) and checked, and the result opened with
            // O_NOFOLLOW again. A dangling link is errc::insecure_path: the
            // file it would make is not there to resolve, and open would
            // make it wherever the link points (audit io-slog 1). A
            // descriptor, or the error named by the name in the tree
            SGCL_API expected<int, error> open_for_writing(string_view name) const;

            SGCL_API expected<void, error> write_file(string_view name, const slice<const byte>& data) const;

            // mkdir_all's directories: as io::mkdir makes one (0777, the umask applied)
            SGCL_API expected<void, error> mkdir(string_view name) const;

            SGCL_API expected<void, error> remove(string_view name) const;

            SGCL_API expected<void, error> rename(string_view from, string_view to) const;

            // The file server's methods (DESIGN 625): each on the directory
            // of the name's last element, opened from the root's descriptor
            // without following a link on the way (O_NOFOLLOW_ANY on macOS:
            // one call; elsewhere an openat walk with
            // O_NOFOLLOW), and the *at call on the element. A name with a
            // link on the way: refused when strict (errc::insecure_path),
            // else followed within the root as os.Root does (realpath, then
            // opened again: a link met then was made meanwhile, refused)
            SGCL_API expected<string, error> resolve(string_view path, bool follow_last) const;

            SGCL_API expected<file_info, error> lstat(string_view name) const;

            SGCL_API expected<string, error> read_link(string_view name) const;

            SGCL_API expected<void, error> symlink(const string& target, string_view name) const;

            SGCL_API expected<void, error> link(string_view existing, string_view name) const;

            SGCL_API expected<fs_file, error> open_file(const string& name, const open_mode& m) const;

            SGCL_API expected<void, error> set_info(string_view name, const info_change& c, bool follow_last) const;

            SGCL_API expected<void, error> rename(string_view from, string_view to, bool replace) const;

            SGCL_API expected<disk_space, error> space(string_view name) const;

            SGCL_API expected<void, error> mkdir(string_view name, permissions p) const;

            // The root's descriptor released (fs::close)
            SGCL_API expected<void, error> close() const;
        };

        // --- a tree in memory -----------------------------------------------

        // A copy of bytes: one buffer, one copy (vector's copy of a range
        // goes element by element, ~0.5 ns a byte)
        SGCL_API vector<byte> copy_of_bytes(const byte* p, size_t n);

        // The order of a directory's names, looked up by a view of a
        // component of a path (no string made for a lookup)
        struct FsNameLess {
            using is_transparent = void;

            SGCL_INLINE_HOT bool operator()(const string& a, const string& b) const noexcept {
                return a.as_string_view() < b.as_string_view();
            }

            SGCL_INLINE_HOT bool operator()(const string& a, std::string_view b) const noexcept {
                return a.as_string_view() < b;
            }

            SGCL_INLINE_HOT bool operator()(std::string_view a, const string& b) const noexcept {
                return a < b.as_string_view();
            }
        };

        // A file or a directory; a directory holds its entries by their
        // names (a name's last component, not its path: a node costs its
        // own name whatever its depth)
        struct MemoryNode {
            bool directory = false;
            vector<byte> data;
            permissions mode = permissions(0644);
            file_time modified;
            sorted_map<string, tracked_ptr<MemoryNode>, FsNameLess> entries;
            // DESIGN 625: a symbolic link (its target), the names a file
            // has (hard links), whether a reader of open() holds the bytes
            // (a write by handle copies them once then), the owner, the
            // access time
            bool symlink = false;
            bool shared = false;
            string target;
            uint64_t links = 1;
            uint64_t handles = 0;   // fs_files open on it
            uint32_t uid = 0;
            uint32_t gid = 0;
            file_time accessed;
        };

        // The tree from its root "." under one lock (std::mutex: the state
        // holds no pointer the lock would keep, the nodes are managed). A
        // name is walked a component after another from the root: time
        // and memory follow the name's length, never a path stored per
        // node (fuzz-caps: one map of whole paths held a chain of depth d
        // in d^2 bytes, 1.6 GB for 80 KB of names)
        struct MemoryTree {
            mutable std::mutex lock;
            tracked_ptr<MemoryNode> root;
            // The limits of memory_fs_options and what is used of them
            // (the files' bytes, the nodes), under the lock
            uint64_t max_bytes = UINT64_MAX;
            uint64_t max_file = UINT64_MAX;
            uint64_t max_nodes = UINT64_MAX;
            uint64_t bytes = 0;
            uint64_t nodes = 1;
            uint64_t symlinks = 0;   // links made: none, and a name is walked as it is

            SGCL_API MemoryTree();

            static file_time now() noexcept {
                return std::chrono::time_point_cast<std::chrono::nanoseconds>(std::chrono::system_clock::now());
            }

            // The node at a name, null when there is none
            SGCL_API tracked_ptr<MemoryNode> find(std::string_view name) const noexcept;

            // The directory a new name goes into: there and a directory
            SGCL_API expected<tracked_ptr<MemoryNode>, error> parent(string_view name, const char* op) const noexcept;

            SGCL_API static file_info info_of(string_view name, const MemoryNode& n) noexcept;

            // The path resolved within the tree (fs::resolve), the lock held
            SGCL_API expected<string, error> resolve(std::string_view path, bool follow_last, const char* op) const;

            // A name with no link on its way (the last element's too when
            // follow_last): the name itself while the tree has no link,
            // else resolved (strict: refused, errc::insecure_path, when a
            // link is there); the lock held
            // A view of the name, or of `held`, which then keeps the resolved name
            SGCL_API expected<string_view, error> link_free(string_view name, bool follow_last, const char* op, string& held, bool strict = false) const;
        };

        struct MemoryFs {
        public:
            using families = sgcl::families<family::file_system>;

            tracked_ptr<MemoryTree> tree = make_tracked<MemoryTree>();
            bool strict = false;   // as DirFs::strict: links refused, never followed

            SGCL_INLINE_HOT expected<string_view, error> link_free(string_view name, bool follow_last, const char* op, string& held) const {
                return tree->link_free(name, follow_last, op, held, strict);
            }

            SGCL_API expected<file_info, error> stat(string_view name) const;

            SGCL_API expected<vector<directory_entry>, error> read_dir(string_view name) const;

            SGCL_API expected<vector<byte>, error> read_file(string_view name) const;

            SGCL_API expected<io::reader, error> open(string_view name) const;

            SGCL_API expected<void, error> write_file(string_view name, const slice<const byte>& data) const;

            SGCL_API expected<void, error> mkdir(string_view name) const;

            // The missing directories of a name made in one walk of it
            SGCL_API expected<void, error> mkdir_all(string_view name) const;

            SGCL_API expected<void, error> remove(string_view name) const;

            SGCL_API expected<void, error> rename(string_view from, string_view to) const;

            SGCL_API expected<string, error> resolve(string_view path, bool follow_last) const;

            SGCL_API expected<file_info, error> lstat(string_view name) const;

            SGCL_API expected<string, error> read_link(string_view name) const;

            SGCL_API expected<void, error> symlink(const string& target, string_view name) const;

            SGCL_API expected<void, error> link(string_view existing, string_view name) const;

            SGCL_API expected<fs_file, error> open_file(const string& name, const open_mode& m) const;

            SGCL_API expected<void, error> set_info(string_view name, const info_change& c, bool follow_last) const;

            SGCL_API expected<void, error> rename(string_view from, string_view to, bool replace) const;

            SGCL_API expected<disk_space, error> space(string_view name) const;

            SGCL_API expected<void, error> mkdir(string_view name, permissions p) const;
        };

        // --- a part of another ----------------------------------------------

        struct SubFs {
        public:
            using families = sgcl::families<family::file_system>;

            io::fs base;
            string dir;

            SGCL_INLINE_HOT string full(string_view name) const noexcept {
                return fs_under(dir, name);
            }

            // the base's error with the name of this file system
            template<class T>
            static expected<T, error> named(expected<T, error> r, string_view name) noexcept {
                if (!r) {
                    return fail(error(r.error().code(), r.error().op(), string(name)));
                }
                return r;
            }

            SGCL_API expected<file_info, error> stat(string_view name) const;

            SGCL_API expected<vector<directory_entry>, error> read_dir(string_view name) const;

            expected<vector<byte>, error> read_file(string_view name) const {
                return named(base.read_file(full(name)), name);
            }

            expected<io::reader, error> open(string_view name) const {
                return named(base.open(full(name)), name);
            }

            expected<void, error> write_file(string_view name, const slice<const byte>& data) const {
                return named(base.write_file(full(name), data), name);
            }

            expected<void, error> mkdir(string_view name) const {
                return named(base.mkdir(full(name)), name);
            }

            SGCL_API expected<void, error> remove(string_view name) const;

            expected<void, error> rename(string_view from, string_view to) const {
                return named(base.rename(full(from), full(to)), from);
            }

            // The walk of the base below `dir`, as a root of its own
            SGCL_API expected<string, error> resolve(string_view path, bool follow_last) const;

            // The links a name meets resolve within this part (fs::resolve's
            // walk over lstat and read_link): read here, never by the base
            SGCL_API expected<file_info, error> lstat(string_view name) const;

            SGCL_API expected<string, error> read_link(string_view name) const;

            SGCL_API expected<void, error> symlink(const string& target, string_view name) const;

            SGCL_API expected<void, error> link(string_view existing, string_view name) const;

            SGCL_API expected<fs_file, error> open_file(const string& name, const open_mode& m) const;

            SGCL_API expected<void, error> set_info(string_view name, const info_change& c, bool follow_last) const;

            SGCL_API expected<void, error> rename(string_view from, string_view to, bool replace) const;

            SGCL_API expected<disk_space, error> space(string_view name) const;

            SGCL_API expected<void, error> mkdir(string_view name, permissions p) const;

            // The base's close (fs::close)
            SGCL_API expected<void, error> close() const;
        };

        // --- one over another -----------------------------------------------

        // Reads from the upper file system where it has the name, from the
        // lower one otherwise; a directory's entries are both's, the
        // upper's where both have a name; writes go to the upper one,
        // whose missing directories on the way are made as the lower has
        // them. A name only the lower has is removed or renamed with EROFS
        // (the lower one is never written)
        struct OverlayFs {
        public:
            using families = sgcl::families<family::file_system>;

            io::fs upper;
            io::fs lower;

            static bool missing(const error& e) noexcept {
                return e.is_not_found();
            }

            SGCL_API expected<file_info, error> stat(string_view name) const;

            SGCL_API expected<vector<directory_entry>, error> read_dir(string_view name) const;

            SGCL_API expected<vector<byte>, error> read_file(string_view name) const;

            SGCL_API expected<io::reader, error> open(string_view name) const;

            // the directories of the name's parent in the upper one, where
            // the lower one has them
            SGCL_API expected<void, error> parents(string_view name) const;

            SGCL_API expected<void, error> write_file(string_view name, const slice<const byte>& data) const;

            SGCL_API expected<void, error> mkdir(string_view name) const;

            SGCL_API expected<void, error> remove(string_view name) const;

            SGCL_API expected<void, error> rename(string_view from, string_view to) const;

            // The walk of both at once: a component the upper's where it
            // has it, else the lower's
            SGCL_API expected<string, error> resolve(string_view path, bool follow_last) const;

            // The upper's where it has the name, else the lower's; a change
            // to a name only the lower has: EROFS, as remove and rename
            SGCL_API expected<file_info, error> lstat(string_view name) const;

            SGCL_API expected<string, error> read_link(string_view name) const;

            SGCL_API expected<void, error> symlink(const string& target, string_view name) const;

            SGCL_API expected<void, error> link(string_view existing, string_view name) const;

            SGCL_API expected<fs_file, error> open_file(const string& name, const open_mode& m) const;

            SGCL_API expected<void, error> set_info(string_view name, const info_change& c, bool follow_last) const;

            SGCL_API expected<void, error> rename(string_view from, string_view to, bool replace) const;

            SGCL_API expected<disk_space, error> space(string_view name) const;

            SGCL_API expected<void, error> mkdir(string_view name, permissions p) const;

            // Both trees' close (fs::close), the upper's error first
            SGCL_API expected<void, error> close() const;
        };

        // --- files compiled into the program --------------------------------

        // A reader of bytes of the program's image, which live as long as it
        struct StaticBytes {
        public:
            using families = sgcl::families<family::reader>;

            const byte* data;
            size_t size;
            size_t at = 0;

            SGCL_INLINE_HOT expected<size_t, error> read(span<byte> buffer) noexcept {
                const size_t n = buffer.size() < size - at ? buffer.size() : size - at;
                copy_bytes(buffer.data(), data + at, n);
                at += n;
                return n;
            }
        };

        // A file of a memory_fs opened: read where the node's bytes lie,
        // which a write never changes (it gives the node new ones); the
        // slice holds them while the reader lives. Nothing is copied at
        // the open (a read_file and a buffer of it were two copies)
        struct NodeBytes {
        public:
            using families = sgcl::families<family::reader>;

            slice<const byte> bytes;
            size_t at = 0;

            SGCL_INLINE_HOT expected<size_t, error> read(span<byte> buffer) noexcept {
                const size_t n = buffer.size() < bytes.size() - at ? buffer.size() : bytes.size() - at;
                copy_bytes(buffer.data(), bytes.data() + at, n);
                at += n;
                return n;
            }
        };

        // The files, and the directories their names imply, read-only;
        // the bytes are the program's image, copied by read_file only
        struct EmbeddedFs {
        public:
            using families = sgcl::families<family::file_system>;

            tracked_ptr<sorted_map<string, int64_t, FsNameLess>> index;   // a name to its file's place, -1 for a directory; looked up by a view
            const embedded_file* files = nullptr;
            file_time built;

            SGCL_API expected<int64_t, error> find(string_view name, const char* op) const noexcept;

            SGCL_API expected<file_info, error> stat(string_view name) const;

            SGCL_API expected<vector<directory_entry>, error> read_dir(string_view name) const;

            SGCL_API expected<vector<byte>, error> read_file(string_view name) const;

            SGCL_API expected<io::reader, error> open(string_view name) const;
        };
    }



    // The disk under a directory, confined to it: a name never leaves it,
    // by its text or by a symbolic link (errc::insecure_path); Go's os.DirFS
    // with os.Root's confinement. The root is resolved now; ENOENT, ENOTDIR
    // when it is no directory
    SGCL_API expected<fs, error> dir_fs(string_view root) noexcept;

    // The limits of a tree in memory, so that a request of a few bytes (a
    // write at a far offset, a size set, a file or a link made after
    // another; a tree served to peers by SFTP or WebDAV) cannot make more
    // than they allow. What the tree keeps is counted by them all: the
    // bytes of its files and its links' targets by max_bytes, its entries
    // by max_nodes — a file, a directory, a link, a hard link's second
    // name, each its node and its name (255 bytes at most, see the names
    // above), at most ~550 bytes of the managed heap. Past them a growth is
    // ENOSPC (EFBIG for one file past max_file), nothing changed — never a
    // managed allocation the heap refuses (which ends the process). Zero:
    // the default, taken when the tree is made from the managed heap's
    // limit H (collector::get_memory_limit(); the machine's memory where
    // there is none): max_bytes and max_file H/4, max_nodes H/4096 — the
    // tree then keeps at most about two thirds of H (a file's buffer holds
    // up to twice its bytes while it grows: H/2; the entries ~H/7); what a
    // reader of open() still holds of a file written since is its own
    struct memory_fs_options {
        uint64_t max_bytes = 0;   // the files' bytes and the links' targets together
        uint64_t max_file = 0;    // one file's bytes
        uint64_t max_nodes = 0;   // files, directories, links and hard links' names
    };

    // An empty tree in memory, every method its own (Go's fstest.MapFS,
    // writable): for tests without a disk and for what a program makes
    // and serves; copies of the handle share the tree. Its limits:
    // memory_fs_options's, the defaults unless given
    SGCL_API fs memory_fs(const memory_fs_options& o = {}) noexcept;

    // ---- per-user mapping and authorization (DESIGN 625)

    // The base seen through a hook: every name a call takes goes to the
    // hook first, with the operation; allow passes it, deny refuses the
    // call (EACCES, the decision's reason in the error's path), replace
    // gives another name (checked as a valid name again: a bad one is
    // errc::invalid_path, never used). The hook runs once per name per
    // call, never on its own result (DESIGN 534: one pass); a hook that
    // throws refuses the call (EACCES, the exception's text in the
    // error's path). A read_dir lists the directory the hook gave, its
    // entries under the names the caller asked for. The base is called
    // with no link followed on the name's way or at its end (a link there:
    // errc::insecure_path), so a link cannot lead past the mapping; links
    // are followed by resolve: the path cleaned as text (".." takes the
    // element before it), mapped once (fs_op::stat), then walked in the
    // base below the root the hook mapped it under (the replacement with
    // the name taken off its end; the base's root for allow), never out of
    // it — an absolute target from that root, ".." stopping at it. Its
    // result is the caller's name, which each call maps again with its own
    // operation (a link into a denied area: the call is denied). A
    // replacement that is no such suffix (a rename): resolve gives the
    // cleaned name as it is. One hook call and one walk of the base:
    // O(the path's length). An empty base (default-constructed) throws
    // std::invalid_argument at the call, never kept
    //     auto home = io::mapped_fs(io::dir_fs("/srv").value(), [user](io::fs_op op, const string& n) {
    //         if (n.starts_with("shared/")) return op == io::fs_op::read ? decision<string>::allow()
    //                                                                     : decision<string>::deny("read-only area");
    //         return decision<string>::replace(io::path::join({"home", user, n}));
    //     });
    SGCL_API fs mapped_fs(const fs& base, function<decision<string>(fs_op op, const string& name)> hook);

    // The upper file system over the lower one (an overlay): see
    // detail::OverlayFs — the upper's names first, writes to it. An empty
    // upper or lower (default-constructed) throws std::invalid_argument
    // at the call, never kept
    SGCL_API fs overlay(const fs& upper, const fs& lower);

    // The files compiled into the program by the CMake function
    // sgcl_embed_files (its header's array), read-only; the directories
    // are those their names imply. A name that is no valid one is left out
    template<size_t N>
    inline fs embedded_fs(const embedded_file (&files)[N]) noexcept {
        return embedded_fs(files, N);
    }

    SGCL_API fs embedded_fs(const embedded_file* files, size_t count) noexcept;
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::io::memory_fs_options) == 24);
    static_assert(alignof(sgcl::io::memory_fs_options) == 8);
}
#endif
// ABI layout end
