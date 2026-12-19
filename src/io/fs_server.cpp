//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// io::fs's methods of a file server (DESIGN 625): resolve, links, files by
// handle, attributes, rename without replacing, space; their implementations
// in dir_fs, memory_fs, sub and overlay; mapped_fs; the walkers each tree is
// walked by, strict views (a file server's: no link ever followed).
#include <sgcl/core/aliases.h>
#include <sgcl/core/decision.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/family.h>
#include <sgcl/core/function.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/io/detail/beneath.h>
#include <sgcl/io/error.h>
#include <sgcl/io/family.h>
#include <sgcl/io/file.h>
#include <sgcl/io/fs.h>
#include <sgcl/io/fs_file.h>
#include <sgcl/io/path.h>
#include <sgcl/io/reader.h>
#include <sgcl/io/virtual_fs.h>
#include <sgcl/core/collector.h>
#include <sgcl/core/detail/os.h>
#include <src/io/detail/dir_walk.h>
#include <src/io/detail/c_text.h>
#include <src/io/detail/fs_server.h>
#include <src/io/fs_file_state.h>

#include <atomic>
#include <cerrno>
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <ctime>
#include <dirent.h>
#include <exception>
#include <fcntl.h>
#include <mutex>
#include <stdexcept>
#include <string>
#include <string_view>
#include <sys/stat.h>
#include <system_error>
#include <unistd.h>
#include <utility>
#include <vector>
#if defined(__APPLE__)
#include <sys/mount.h>
#include <sys/param.h>
#else
#include <sys/statvfs.h>
#endif

namespace sgcl::inline v1::io::detail {
    namespace {
        // An errno value as io's error of a call
        unexpected<error> errno_fail(int e, const char* op, string_view name) noexcept {
            return fail(error(error_code(e, std::generic_category()), op, string(name)));
        }

        // The walk's own error (a look of a file system that failed with an
        // io error of its own: errc::insecure_path, ...): this value, the
        // error kept by the walker
        constexpr int WalkerError = -1;

        // What a walk of the names of a file system of the program's may
        // join: each look joins the walked part and a component, so a walk
        // of d levels joins ~d^2/2 bytes; past this the walk stops
        // (ENAMETOOLONG: about 500 levels of one-byte names)
        constexpr size_t TableWalkBudget = size_t(256) << 10;

        // The walk over an io::fs's table, by names: lstat (stat for a file
        // system without links) and read_link of the name joined so far
        class TableWalker final : public FsWalker {
        public:
            TableWalker(const FsTable& t, void* o) noexcept
            : _t(t)
            , _o(o) {
            }

            bool by_names() const noexcept override {
                return true;
            }

            int root() override {
                return 0;
            }

            int look(std::string_view done, std::string_view component, kind& k) override {
                std::string_view n;
                if (int e = _join(done, component, n); e) {
                    return e;
                }
                auto r = _t.has_links ? _t.lstat(_o, n) : _t.stat(_o, n);
                if (!r) {
                    if (r.error().code() == std::errc::no_such_file_or_directory) {
                        k = kind::missing;
                        return 0;
                    }
                    failure = r.error();
                    return WalkerError;
                }
                k = r->is_directory() ? kind::directory : r->is_symlink() ? kind::link : kind::other;
                return 0;
            }

            int read_link(std::string_view done, std::string_view component, std::string& target) override {
                std::string_view n;
                if (int e = _join(done, component, n); e) {
                    return e;
                }
                auto r = _t.read_link(_o, n);
                if (!r) {
                    failure = r.error();
                    return WalkerError;
                }
                target.assign(r->data(), r->size());
                return 0;
            }

            int enter(std::string_view, std::string_view) override {
                return 0;
            }

            int up(std::string_view) override {
                return 0;
            }

            optional<error> failure;

        private:
            // The name a look is given, a view of the component or of the
            // walker's own buffer (the table takes a view: no string a look)
            int _join(std::string_view done, std::string_view component, std::string_view& out) {
                _joined += done.size() + 1 + component.size();
                if (_joined > TableWalkBudget) {
                    return ENAMETOOLONG;
                }
                if (done.empty()) {
                    out = component;
                    return 0;
                }
                _name.clear();
                _name.reserve(done.size() + 1 + component.size());
                _name.append(done).append(1, '/').append(component);
                out = _name;
                return 0;
            }

            const FsTable& _t;
            void* _o;
            size_t _joined = 0;
            std::string _name;
        };

        // The walk of a tree in memory by its nodes: the directories walked
        // into on a stack (".." pops). `locks`: each look takes the tree's
        // lock (a walk below sub, overlay or mapped_fs); else the caller
        // holds it for the whole walk (memory_fs's own resolve)
        class MemoryWalker final : public FsWalker {
        public:
            MemoryWalker(const MemoryTree& t, bool locks) noexcept
            : _t(t)
            , _locks(locks) {
            }

            int root() override {
                _stack.clear();
                _stack.push_back(_t.root);
                return 0;
            }

            int look(std::string_view, std::string_view component, kind& k) override {
                Held g(*this);
                const MemoryNode& cur = *_stack.back();
                auto it = cur.entries.find(component);
                if (it == cur.entries.end()) {
                    k = kind::missing;
                    return 0;
                }
                const MemoryNode& n = *it->second;
                k = n.directory ? kind::directory : n.symlink ? kind::link : kind::other;
                return 0;
            }

            int read_link(std::string_view, std::string_view component, std::string& target) override {
                Held g(*this);
                const MemoryNode& cur = *_stack.back();
                auto it = cur.entries.find(component);
                if (it == cur.entries.end() || !it->second->symlink) {
                    return EINVAL;
                }
                target.assign(it->second->target.data(), it->second->target.size());
                return 0;
            }

            int enter(std::string_view, std::string_view component) override {
                Held g(*this);
                const MemoryNode& cur = *_stack.back();
                auto it = cur.entries.find(component);
                if (it == cur.entries.end() || !it->second->directory) {
                    return ENOTDIR;
                }
                _stack.push_back(it->second);
                return 0;
            }

            int up(std::string_view) override {
                if (_stack.size() > 1) {
                    _stack.pop_back();
                }
                return 0;
            }

        private:
            struct Held {
                const MemoryWalker& w;

                explicit Held(const MemoryWalker& walker) noexcept
                : w(walker) {
                    if (w._locks) {
                        w._t.lock.lock();
                    }
                }

                ~Held() {
                    if (w._locks) {
                        w._t.lock.unlock();
                    }
                }
            };

            const MemoryTree& _t;
            const bool _locks;
            vector<tracked_ptr<MemoryNode>> _stack;   // a managed vector on this stack
        };

        // A walker below a directory of another's tree, as a root of its
        // own (sub, a mapped root): the directory walked into at root(), no
        // link on its way (WalkLinkToRoot); the inner walker given the
        // names under it when it looks by names. fs_walk never goes up past
        // the root, so the walk never leaves the directory
        class RootedWalker final : public FsWalker {
        public:
            RootedWalker(FsWalker& inner, std::string_view dir) noexcept
            : _inner(inner)
            , _dir(dir == "." ? std::string_view() : dir) {
            }

            bool by_names() const noexcept override {
                return _inner.by_names();
            }

            int root() override {
                if (int e = _inner.root(); e) {
                    return e;
                }
                std::string_view walked;
                for (size_t at = 0; at < _dir.size();) {
                    size_t slash = _dir.find('/', at);
                    if (slash == std::string_view::npos) {
                        slash = _dir.size();
                    }
                    const std::string_view c = _dir.substr(at, slash - at);
                    kind k = kind::missing;
                    if (int e = _inner.look(walked, c, k); e) {
                        return e;
                    }
                    if (k == kind::link) {
                        return WalkLinkToRoot;
                    }
                    if (k != kind::directory) {
                        return k == kind::missing ? ENOENT : ENOTDIR;
                    }
                    if (int e = _inner.enter(walked, c); e) {
                        return e;
                    }
                    walked = _dir.substr(0, slash);
                    at = slash + 1;
                }
                return 0;
            }

            int look(std::string_view done, std::string_view component, kind& k) override {
                return _inner.look(_name(done), component, k);
            }

            int read_link(std::string_view done, std::string_view component, std::string& target) override {
                return _inner.read_link(_name(done), component, target);
            }

            int enter(std::string_view done, std::string_view component) override {
                return _inner.enter(_name(done), component);
            }

            int up(std::string_view done) override {
                return _inner.up(_name(done));
            }

            bool skips() const noexcept override {
                return _inner.skips();
            }

            int skip(std::string_view done, const std::string_view* parts, size_t n, size_t& k) override {
                return _inner.skip(_name(done), parts, n, k);
            }

        private:
            // the name in the inner tree, joined only for a walker by names
            std::string_view _name(std::string_view done) {
                if (_dir.empty() || !_inner.by_names()) {
                    return done;
                }
                _joined.assign(_dir);
                if (!done.empty()) {
                    _joined += '/';
                    _joined.append(done);
                }
                return _joined;
            }

            FsWalker& _inner;
            std::string_view _dir;
            std::string _joined;
        };

        // The walk of an overlay: both trees walked at once, each component
        // the upper's where it has it, else the lower's; a directory one of
        // them lacks counted as levels below it, so ".." comes back to it
        class OverlayWalker final : public FsWalker {
        public:
            OverlayWalker(FsWalker& upper, FsWalker& lower) noexcept
            : _u(upper)
            , _l(lower) {
            }

            bool by_names() const noexcept override {
                return _u.by_names() || _l.by_names();
            }

            int root() override {
                _u_missing = _l_missing = 0;
                if (int e = _u.root(); e) {
                    return e;
                }
                return _l.root();
            }

            int look(std::string_view done, std::string_view component, kind& k) override {
                k = kind::missing;
                _from_upper = false;
                if (_u_missing == 0) {
                    if (int e = _u.look(done, component, k); e) {
                        return e;
                    }
                    if (k != kind::missing) {
                        _from_upper = true;
                        return 0;
                    }
                }
                if (_l_missing == 0) {
                    return _l.look(done, component, k);
                }
                return 0;
            }

            int read_link(std::string_view done, std::string_view component, std::string& target) override {
                return _from_upper ? _u.read_link(done, component, target) : _l.read_link(done, component, target);
            }

            int enter(std::string_view done, std::string_view component) override {
                // the side the look found it on has it as a directory; the
                // other is asked (the upper missing it, or a lower directory
                // beside an upper one: both read_dir's)
                if (_u_missing == 0 && _from_upper) {
                    if (int e = _u.enter(done, component); e) {
                        return e;
                    }
                } else {
                    ++_u_missing;
                }
                if (_l_missing == 0) {
                    kind k = kind::directory;
                    if (_from_upper) {
                        if (int e = _l.look(done, component, k); e) {
                            return e;
                        }
                    }
                    if (k == kind::directory) {
                        return _l.enter(done, component);
                    }
                }
                ++_l_missing;
                return 0;
            }

            int up(std::string_view done) override {
                if (_u_missing) {
                    --_u_missing;
                } else if (int e = _u.up(done); e) {
                    return e;
                }
                if (_l_missing) {
                    --_l_missing;
                    return 0;
                }
                return _l.up(done);
            }

        private:
            FsWalker& _u;
            FsWalker& _l;
            size_t _u_missing = 0;
            size_t _l_missing = 0;
            bool _from_upper = false;
        };

        // A walk's answer as io's error
        expected<string, error> walked(int e, const optional<error>& failure, const char* op, string_view path, std::string& out) {
            if (e == WalkerError && failure) {
                return fail(error(failure->code(), op, string(path)));
            }
            if (e == WalkLinkToRoot) {
                return fail(error(errc::insecure_path, op, string(path)));
            }
            if (e) {
                return errno_fail(e, op, path);
            }
            return string(out);
        }

        // The directory of a name's last element opened from the root's
        // descriptor without following a link anywhere on the way
        // (O_NOFOLLOW_ANY: one call; elsewhere a walk, each
        // part with O_NOFOLLOW), and the element ("." for the root itself):
        // the root's descriptor for a name in the root, else one opened into
        // `owned`. -1 and errno (ELOOP: a link on the way)
        int open_dir_of(int root, std::string_view name, std::string& leaf, UniqueFd& owned) noexcept {
            std::string_view dir;
            if (name == ".") {
                leaf = ".";
            } else {
                const size_t slash = name.rfind('/');
                if (slash == std::string_view::npos) {
                    leaf.assign(name);
                } else {
                    dir = name.substr(0, slash);
                    leaf.assign(name.substr(slash + 1));
                }
            }
            if (dir.empty()) {
                return root;
            }
            ++dir_walk_calls;
#if defined(O_NOFOLLOW_ANY)
            if (dir.size() < PATH_MAX) {
                const std::string p(dir);
                // O_NOFOLLOW_ANY alone: with O_NOFOLLOW the call is EINVAL
                const int fd = beneath::openat_retry(root, p.c_str(), (BeneathDirectoryFlags & ~O_NOFOLLOW) | O_NOFOLLOW_ANY);
                if (fd >= 0) {
                    owned.reset(fd);
                }
                return fd;
            }
            // a path past PATH_MAX, which io::fs's calls refuse before
            // (ENAMETOOLONG): the walk, a part at a time
#endif
            std::vector<std::string_view> parts;
            if (!beneath_parts(dir, parts)) {
                errno = EINVAL;
                return -1;
            }
            dir_walk_calls += parts.size() - 1;
            const int fd = open_parts_beneath(root, parts, parts.size(), false);
            if (fd >= 0) {
                owned.reset(fd);
            }
            return fd;
        }

        // The type of an entry looked at without following it
        bool is_link_at(int dir, const std::string& leaf) noexcept {
            struct ::stat st;
            return ::fstatat(dir, leaf.c_str(), &st, AT_SYMLINK_NOFOLLOW) == 0 && S_ISLNK(st.st_mode);
        }

        int open_retry(int dir, const char* name, int flags, mode_t mode) noexcept {
            int fd;
            do {
                fd = ::openat(dir, name, flags, mode);
            } while (fd < 0 && errno == EINTR);
            return fd;
        }
    }

    // --- dir_fs -------------------------------------------------------------------

    namespace {
        // DirRoot::uses: the calls in progress below, the close's two bits above
        constexpr uint64_t RootClosed = uint64_t(1) << 62;
        constexpr uint64_t RootReleased = uint64_t(1) << 63;

        // The descriptor closed by whichever finds the root closed with no
        // call in progress first: one exchange from exactly RootClosed
        void root_release(DirRoot& r) noexcept {
            uint64_t closed = RootClosed;
            if (r.uses.compare_exchange_strong(closed, RootClosed | RootReleased, std::memory_order_acq_rel) && r.fd >= 0) {
                ::close(r.fd);
            }
        }

        // A call of a dir_fs on its root's descriptor: counted for its
        // whole length, so that a close meanwhile leaves the descriptor
        // to the call's end (fs::close, DESIGN 997); false once the tree is
        // closed, the call then answering EBADF. The root is the DirFs's,
        // which the fs value making the call holds for the call
        class RootUse {
        public:
            explicit RootUse(const DirFs& d) noexcept
            : _r(d.at.get()) {
                if (_r && (_r->uses.fetch_add(1, std::memory_order_acquire) & RootClosed)) [[unlikely]] {
                    _leave();
                }
            }

            RootUse(const RootUse&) = delete;
            RootUse& operator=(const RootUse&) = delete;

            ~RootUse() {
                if (_r) {
                    _leave();
                }
            }

            explicit operator bool() const noexcept {
                return _r != nullptr;
            }

        private:
            void _leave() noexcept {
                if (_r->uses.fetch_sub(1, std::memory_order_acq_rel) == (RootClosed | 1)) {
                    root_release(*_r);
                }
                _r = nullptr;
            }

            DirRoot* _r;
        };
    }

    // The collector's sweep: the descriptor when no close released it
    DirRoot::~DirRoot() {
        if (fd >= 0 && !(uses.load(std::memory_order_acquire) & RootReleased)) {
            ::close(fd);
        }
    }

    auto DirFs::close() const -> expected<void, error> {
        if (at) {
            const uint64_t was = at->uses.fetch_or(RootClosed, std::memory_order_acq_rel);
            if (!(was & RootClosed) && (was & ~(RootClosed | RootReleased)) == 0) {
                root_release(*at);   // no call in progress: now; else the last one's end
            }
        }
        return {};
    }

    namespace {
        int root_fd(const DirFs& d) noexcept {
            return d.at ? d.at->fd : -1;
        }

        // A path the system resolved (realpath) as a name under the root:
        // the part past the root's own resolved path ("." for the root), or
        // errc::insecure_path when it ends outside, as dir_fs refuses one
        expected<std::string, error> under_root(const DirFs& d, std::string_view resolved, const char* op, string_view name) {
            const std::string_view base = d.real.as_string_view();
            if (resolved == base) {
                return std::string(".");
            }
            const bool slash_root = !base.empty() && base.back() == '/';
            const bool inside = resolved.size() > base.size() && resolved.substr(0, base.size()) == base && (slash_root || resolved[base.size()] == '/');
            if (!inside) {
                return fail(error(errc::insecure_path, op, string(name)));
            }
            return std::string(resolved.substr(base.size() + (slash_root ? 0 : 1)));
        }

        // The name with the links on its way followed as dir_fs follows
        // them everywhere (the system's resolution, then refused when it
        // leaves the root): its parent resolved (realpath), the last
        // element as it is
        expected<std::string, error> os_parent_resolved(const DirFs& d, string_view name, const char* op) {
            const std::string_view n = name;
            const size_t slash = n.rfind('/');
            if (slash == std::string_view::npos) {
                return std::string(n);   // in the root itself: no link on the way
            }
            std::string dir(d.real.as_string_view());
            dir += '/';
            dir.append(n.substr(0, slash));
            char resolved[PATH_MAX];
            if (!::realpath(dir.c_str(), resolved)) {
                return fail(last_error(op, string(name)));
            }
            auto rel = under_root(d, resolved, op, name);
            if (!rel) {
                return fail(rel);
            }
            const std::string_view leaf = n.substr(slash + 1);
            return *rel == "." ? std::string(leaf) : *rel + "/" + std::string(leaf);
        }

        // The directory of a name's last element with no link on the way:
        // opened at once (the common case: a name a server resolved), or —
        // the program's own call on a name with a link in it — the links on
        // its way followed as dir_fs follows them and opened again; a link
        // met then was made meanwhile. Strict (a server's view): any link
        // on the way refused. errc::insecure_path for both
        expected<int, error> dir_parent(const DirFs& d, string_view name, std::string& leaf, UniqueFd& owned, const char* op) {
            int fd = open_dir_of(root_fd(d), name, leaf, owned);
            if (fd >= 0) {
                return fd;
            }
            if (errno != ELOOP) {
                return fail(last_error(op, string(name)));
            }
            if (d.strict) {
                return fail(error(errc::insecure_path, op, string(name)));
            }
            auto resolved = os_parent_resolved(d, name, op);
            if (!resolved) {
                return fail(resolved);
            }
            fd = open_dir_of(root_fd(d), *resolved, leaf, owned);
            if (fd >= 0) {
                return fd;
            }
            if (errno == ELOOP) {
                return fail(error(errc::insecure_path, op, string(name)));
            }
            return fail(last_error(op, string(name)));
        }

        // The name with its last element followed too (a link there): the
        // system's resolution of the whole name, which must exist (a
        // dangling link is errc::insecure_path: what it would make is not
        // there to check), refused when it leaves the root
        expected<string, error> dir_followed(const DirFs& d, string_view name, const char* op) {
            std::string full(d.real.as_string_view());
            full += '/';
            full.append(name);
            char resolved[PATH_MAX];
            if (!::realpath(full.c_str(), resolved)) {
                if (errno == ENOENT) {
                    return fail(error(errc::insecure_path, op, string(name)));
                }
                return fail(last_error(op, string(name)));
            }
            auto rel = under_root(d, resolved, op, name);
            if (!rel) {
                return fail(rel);
            }
            return string(*rel);
        }

        // An entry's type from the listing, or by fstatat when the system
        // does not say (DT_UNKNOWN)
        file_type listed_type(int dir, const struct ::dirent* de) noexcept {
            switch (de->d_type) {
                case DT_REG: return file_type::regular;
                case DT_DIR: return file_type::directory;
                case DT_LNK: return file_type::symlink;
                case DT_BLK: return file_type::block;
                case DT_CHR: return file_type::character;
                case DT_FIFO: return file_type::fifo;
                case DT_SOCK: return file_type::socket;
                case DT_UNKNOWN: break;
                default: return file_type::unknown;
            }
            struct ::stat st;
            return ::fstatat(dir, de->d_name, &st, AT_SYMLINK_NOFOLLOW) == 0 ? type_of(st.st_mode) : file_type::unknown;
        }
    }

    int DirFs::open_unlinked(string_view name) const noexcept {
#if defined(O_NOFOLLOW_ANY)
        if (name.size() < PATH_MAX) {
            return open_retry(root_fd(*this), io::detail::CText(name).c_str(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW_ANY, 0);
        }
#endif
        std::string leaf;
        UniqueFd owned;
        const int dir = open_dir_of(root_fd(*this), name, leaf, owned);
        if (dir < 0) {
            return -1;
        }
        return open_retry(dir, leaf.c_str(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW, 0);
    }

    // stat with no link on the way or at the end: one fstatat from the
    // root's descriptor (AT_SYMLINK_NOFOLLOW_ANY); where the flag is
    // missing, the directory by the walk and its entry, a link
    // there refused. 0, or -1 and errno (ELOOP: a link met)
    namespace {
        int stat_unlinked(const DirFs& d, string_view name, struct ::stat& st) noexcept {
#if defined(AT_SYMLINK_NOFOLLOW_ANY)
            if (name.size() < PATH_MAX) {
                // the flag answers a link at the end as lstat does: one to follow
                if (::fstatat(root_fd(d), io::detail::CText(name).c_str(), &st, AT_SYMLINK_NOFOLLOW_ANY) != 0) {
                    return -1;
                }
                if (S_ISLNK(st.st_mode)) {
                    errno = ELOOP;
                    return -1;
                }
                return 0;
            }
#endif
            std::string leaf;
            UniqueFd owned;
            const int dir = open_dir_of(root_fd(d), name, leaf, owned);
            if (dir < 0 || ::fstatat(dir, leaf.c_str(), &st, AT_SYMLINK_NOFOLLOW) != 0) {
                return -1;
            }
            if (S_ISLNK(st.st_mode)) {
                errno = ELOOP;
                return -1;
            }
            return 0;
        }
    }

    auto DirFs::stat(string_view name) const -> expected<file_info, error> {
        RootUse use(*this);
        if (!use) [[unlikely]] {
            return fs_fail(std::errc::bad_file_descriptor, "stat", name);   // closed (fs::close)
        }
        struct ::stat st;
        if (stat_unlinked(*this, name, st) == 0) {
            return info_of(st, name);   // the name base(name), "." for "." too: one string
        }
        if (errno != ELOOP) {
            return fail(last_error("stat", string(name)));
        }
        if (strict) {
            return fail(error(errc::insecure_path, "stat", string(name)));
        }
        auto p = path_of(name, "stat");
        if (!p) {
            return fail(p);
        }
        auto s = io::stat(*p);
        if (!s) {
            return fail(error(s.error().code(), "stat", string(name)));
        }
        s->name = name == "." ? string(".") : string(io::path::detail::base_view(name));
        return s;
    }

    // read_dir and remove by descriptors (DESIGN 625): the directory of the
    // name opened without following a link on the way, so that a name a
    // server resolved costs one open, at any depth
    auto DirFs::read_dir(string_view name) const -> expected<vector<directory_entry>, error> {
        RootUse use(*this);
        if (!use) [[unlikely]] {
            return fs_fail(std::errc::bad_file_descriptor, "read_dir", name);   // closed (fs::close)
        }
        std::string_view target = name;
        string followed;   // the name with its last link followed, which target then views
        for (int attempt = 0;; ++attempt) {
            std::string leaf;
            UniqueFd owned;
            auto fd = dir_parent(*this, target, leaf, owned, "read_dir");
            if (!fd) {
                return fail(fd);
            }
            int list = open_retry(*fd, leaf.c_str(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC, 0);
            if (list < 0) {
                const int e = errno;
                // a link at the end (Linux answers ENOTDIR to O_DIRECTORY on one)
                if ((e == ELOOP || e == ENOTDIR) && attempt == 0) {
                    struct ::stat st;
                    if (::fstatat(*fd, leaf.c_str(), &st, AT_SYMLINK_NOFOLLOW) == 0 && S_ISLNK(st.st_mode)) {
                        if (strict) {
                            return fail(error(errc::insecure_path, "read_dir", string(name)));
                        }
                        auto r = dir_followed(*this, name, "read_dir");
                        if (!r) {
                            return fail(r);
                        }
                        followed = *r;
                        target = followed.as_string_view();
                        continue;
                    }
                }
                return errno_fail(e == ELOOP ? ENOTDIR : e, "read_dir", name);
            }
            DIR* d = ::fdopendir(list);
            if (!d) {
                const int e = errno;
                ::close(list);
                return errno_fail(e, "read_dir", name);
            }
            vector<directory_entry> out;
            for (;;) {
                errno = 0;
                const struct ::dirent* de = ::readdir(d);
                if (!de) {
                    if (const int e = errno) {
                        ::closedir(d);
                        return errno_fail(e, "read_dir", name);
                    }
                    break;
                }
                const char* n = de->d_name;
                if (n[0] == '.' && (n[1] == 0 || (n[1] == '.' && n[2] == 0))) {
                    continue;
                }
                directory_entry e;
                e.name = string(std::string_view(n));
                e.path = fs_join(name, e.name);
                e.type = listed_type(::dirfd(d), de);
                out.push_back(std::move(e));
            }
            ::closedir(d);
            std::sort(out.begin(), out.end(), [](const directory_entry& a, const directory_entry& b) { return a.name < b.name; });
            return out;
        }
    }

    auto DirFs::read_file(string_view name) const -> expected<vector<byte>, error> {
        RootUse use(*this);
        if (!use) [[unlikely]] {
            return fs_fail(std::errc::bad_file_descriptor, "read_file", name);   // closed (fs::close)
        }
        if (const int fd = open_unlinked(name); fd >= 0) {
            // a file of the call, without the name: its errors are named again below
            io::file f = io::from_fd(fd);
            auto bytes = detail::_block_read_open_file(f, string());
            (void)f.close();
            if (!bytes) {
                return fail(error(bytes.error().code(), "read_file", string(name)));
            }
            return bytes;
        } else if (errno != ELOOP) {
            return fail(last_error("read_file", string(name)));
        }
        if (strict) {
            return fail(error(errc::insecure_path, "read_file", string(name)));
        }
        auto p = path_of(name, "read_file");
        if (!p) {
            return fail(p);
        }
        auto bytes = io::read_file(*p);
        if (!bytes) {
            return fail(error(bytes.error().code(), "read_file", string(name)));
        }
        return bytes;
    }

    auto DirFs::open(string_view name) const -> expected<io::reader, error> {
        RootUse use(*this);
        if (!use) [[unlikely]] {
            return fs_fail(std::errc::bad_file_descriptor, "open", name);   // closed (fs::close)
        }
        if (const int fd = open_unlinked(name); fd >= 0) {
            return io::reader(io::from_fd(fd, string(name)));   // the reader's file keeps the name for its errors
        } else if (errno != ELOOP) {
            return fail(last_error("open", string(name)));
        }
        if (strict) {
            return fail(error(errc::insecure_path, "open", string(name)));
        }
        auto p = path_of(name, "open");
        if (!p) {
            return fail(p);
        }
        auto f = io::open(*p);
        if (!f) {
            return fail(error(f.error().code(), "open", string(name)));
        }
        return io::reader(*f);
    }

    auto DirFs::open_for_writing(string_view name) const -> expected<int, error> {
        constexpr int Flags = O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC;
        {
            std::string leaf;
            UniqueFd owned;
            int fd = -1;
#if defined(O_NOFOLLOW_ANY)
            if (name.size() < PATH_MAX) {
                fd = open_retry(root_fd(*this), io::detail::CText(name).c_str(), Flags | O_NOFOLLOW_ANY, 0666);
            } else
#endif
            {
                const int dir = open_dir_of(root_fd(*this), name, leaf, owned);
                fd = dir < 0 ? -1 : open_retry(dir, leaf.c_str(), Flags | O_NOFOLLOW, 0666);
            }
            if (fd >= 0) {
                return fd;
            }
            if (errno != ELOOP) {
                return fail(last_error("write_file", string(name)));
            }
            if (strict) {
                return fail(error(errc::insecure_path, "write_file", string(name)));
            }
        }
        auto opened = [](const char* p, int flags) {
            int fd;
            do {
                fd = ::open(p, flags, 0666);
            } while (fd < 0 && errno == EINTR);
            return fd;
        };
        auto p = path_of(name, "write_file", false);
        if (!p) {
            return fail(p);
        }
        if (const int fd = opened(p->c_str(), Flags | O_NOFOLLOW); fd >= 0) {
            return fd;
        } else if (errno != ELOOP) {
            return fail(last_error("write_file", string(name)));
        }
        // the last element a link: to a file that exists under the root, or refused
        char resolved[PATH_MAX];
        if (!::realpath(p->c_str(), resolved)) {
            if (errno == ENOENT || errno == ENOTDIR) {
                return fail(error(errc::insecure_path, "write_file", string(name)));
            }
            return fail(last_error("write_file", string(name)));
        }
        const std::string_view r(resolved);
        const std::string_view base = real.as_string_view();
        const bool inside = r.size() > base.size() && r.substr(0, base.size()) == base && (base.back() == '/' || r[base.size()] == '/');
        if (!inside) {
            return fail(error(errc::insecure_path, "write_file", string(name)));
        }
        if (const int fd = opened(resolved, Flags | O_NOFOLLOW); fd >= 0) {
            return fd;
        }
        if (errno == ELOOP) {   // made a link again since the realpath
            return fail(error(errc::insecure_path, "write_file", string(name)));
        }
        return fail(last_error("write_file", string(name)));
    }

    auto DirFs::write_file(string_view name, const slice<const byte>& data) const -> expected<void, error> {
        RootUse use(*this);
        if (!use) [[unlikely]] {
            return fs_fail(std::errc::bad_file_descriptor, "write_file", name);   // closed (fs::close)
        }
        if (name == ".") {
            return fail(error(std::make_error_code(std::errc::is_a_directory), "write_file", string(name)));
        }
        auto fd = open_for_writing(name);
        if (!fd) {
            return fail(fd);
        }
        io::file f = io::from_fd(*fd);   // the call's own: its errors are named again below
        auto w = f.write(data);
        auto c = f.close();
        if (!w) {
            return fail(error(w.error().code(), "write_file", string(name)));
        }
        if (!c) {
            return fail(error(c.error().code(), "write_file", string(name)));
        }
        return {};
    }

    auto DirFs::mkdir(string_view name) const -> expected<void, error> {
        RootUse use(*this);
        if (!use) [[unlikely]] {
            return fs_fail(std::errc::bad_file_descriptor, "mkdir", name);   // closed (fs::close)
        }
        return mkdir(name, permissions(0777));
    }

    auto DirFs::rename(string_view from, string_view to) const -> expected<void, error> {
        RootUse use(*this);
        if (!use) [[unlikely]] {
            return fs_fail(std::errc::bad_file_descriptor, "rename", from);   // closed (fs::close)
        }
        return rename(from, to, true);
    }

    auto DirFs::remove(string_view name) const -> expected<void, error> {
        RootUse use(*this);
        if (!use) [[unlikely]] {
            return fs_fail(std::errc::bad_file_descriptor, "remove", name);   // closed (fs::close)
        }
        std::string leaf;
        UniqueFd owned;
        auto fd = dir_parent(*this, name, leaf, owned, "remove");
        if (!fd) {
            return fail(fd);
        }
        struct ::stat st;
        if (::fstatat(*fd, leaf.c_str(), &st, AT_SYMLINK_NOFOLLOW) != 0) {
            return fail(last_error("remove", string(name)));
        }
        if (::unlinkat(*fd, leaf.c_str(), S_ISDIR(st.st_mode) ? AT_REMOVEDIR : 0) != 0) {
            return fail(last_error("remove", string(name)));
        }
        return {};
    }

    namespace {
        // Whether a path has an element "." or ".." (which the walk takes
        // as elements: ".." stops at the root, and an element before
        // either is no last one, so it must be a directory that is there)
        bool has_dot_element(std::string_view p) noexcept {
            for (size_t at = p.find('.'); at != std::string_view::npos; at = p.find('.', at + 1)) {
                if (at > 0 && p[at - 1] != '/') {
                    continue;
                }
                const size_t end = at + 1 < p.size() && p[at + 1] == '.' ? at + 2 : at + 1;
                if (end == p.size() || p[end] == '/') {
                    return true;
                }
            }
            return false;
        }
    }

    auto DirFs::resolve(string_view path, bool follow_last) const -> expected<string, error> {
        RootUse use(*this);
        if (!use) [[unlikely]] {
            return fs_fail(std::errc::bad_file_descriptor, "resolve", path);   // closed (fs::close)
        }
#if defined(AT_SYMLINK_NOFOLLOW_ANY)
        // The common case in one call (review c1-g1 R2): a path without "."
        // or ".." whose elements are there with no link anywhere on the way
        // (AT_SYMLINK_NOFOLLOW_ANY: ELOOP for one) is its own answer, its
        // text cleaned; a last element not there is too (a name to make)
        // when its directory is. Else the walk below, which a link, a
        // missing directory or a file on the way needs (DiskWalker: a run of
        // directories in one call, a link in it found by halving)
        std::string clean;
        if (!has_dot_element(path) && fs_clean(path, clean) == 0) {
            if (clean == ".") {
                return string(clean);
            }
            struct ::stat st;
            if (::fstatat(root_fd(*this), clean.c_str(), &st, AT_SYMLINK_NOFOLLOW_ANY) == 0) {
                if (!follow_last || !S_ISLNK(st.st_mode)) {
                    return string(clean);
                }
            } else if (errno == ENOENT) {
                const size_t slash = clean.rfind('/');
                if (slash == std::string::npos) {
                    return string(clean);
                }
                const std::string dir = clean.substr(0, slash);
                if (::fstatat(root_fd(*this), dir.c_str(), &st, AT_SYMLINK_NOFOLLOW_ANY) == 0 && S_ISDIR(st.st_mode)) {
                    return string(clean);
                }
            }
        }
#endif
        std::string out;
        if (int e = dir_walk(root_fd(*this), path, follow_last, out); e) {
            return errno_fail(e, "resolve", path);
        }
        return string(out);
    }

    auto DirFs::lstat(string_view name) const -> expected<file_info, error> {
        RootUse use(*this);
        if (!use) [[unlikely]] {
            return fs_fail(std::errc::bad_file_descriptor, "lstat", name);   // closed (fs::close)
        }
#if defined(AT_SYMLINK_NOFOLLOW_ANY)
        // one call where no link lies on the way (the common case: a name a
        // server resolved); ELOOP: a link somewhere, the walk below
        if (name.size() < PATH_MAX) {
            struct ::stat st;
            if (::fstatat(root_fd(*this), io::detail::CText(name).c_str(), &st, AT_SYMLINK_NOFOLLOW_ANY) == 0) {
                file_info i = info_of(st, name);
                if (name == ".") {
                    i.name = string(".");
                }
                return i;
            }
            if (errno != ELOOP) {
                return fail(last_error("lstat", string(name)));
            }
        }
#endif
        std::string leaf;
        UniqueFd owned;
        auto fd = dir_parent(*this, name, leaf, owned, "lstat");
        if (!fd) {
            return fail(fd);
        }
        struct ::stat st;
        if (::fstatat(*fd, leaf.c_str(), &st, AT_SYMLINK_NOFOLLOW) != 0) {
            return fail(last_error("lstat", string(name)));
        }
        file_info i = info_of(st, name);
        if (name == ".") {
            i.name = string(".");
        }
        return i;
    }

    auto DirFs::read_link(string_view name) const -> expected<string, error> {
        RootUse use(*this);
        if (!use) [[unlikely]] {
            return fs_fail(std::errc::bad_file_descriptor, "read_link", name);   // closed (fs::close)
        }
        std::string leaf;
        UniqueFd owned;
        auto fd = dir_parent(*this, name, leaf, owned, "read_link");
        if (!fd) {
            return fail(fd);
        }
        char buf[FsMaxResolved + 1];
        const ssize_t n = ::readlinkat(*fd, leaf.c_str(), buf, sizeof buf);
        if (n < 0) {
            return fail(last_error("read_link", string(name)));
        }
        if (size_t(n) > FsMaxResolved) {
            return errno_fail(ENAMETOOLONG, "read_link", name);
        }
        return string(buf, size_t(n));
    }

    auto DirFs::symlink(const string& target, string_view name) const -> expected<void, error> {
        RootUse use(*this);
        if (!use) [[unlikely]] {
            return fs_fail(std::errc::bad_file_descriptor, "symlink", name);   // closed (fs::close)
        }
        std::string leaf;
        UniqueFd owned;
        auto fd = dir_parent(*this, name, leaf, owned, "symlink");
        if (!fd) {
            return fail(fd);
        }
        if (::symlinkat(target.c_str(), *fd, leaf.c_str()) != 0) {
            return fail(last_error("symlink", string(name)));
        }
        return {};
    }

    auto DirFs::link(string_view existing, string_view name) const -> expected<void, error> {
        RootUse use(*this);
        if (!use) [[unlikely]] {
            return fs_fail(std::errc::bad_file_descriptor, "link", name);   // closed (fs::close)
        }
        std::string from_leaf, to_leaf;
        UniqueFd from_owned, to_owned;
        auto from = dir_parent(*this, existing, from_leaf, from_owned, "link");
        if (!from) {
            return fail(from);
        }
        // never a link (macOS's link(2) follows one, wherever it points) nor a directory
        struct ::stat st;
        if (::fstatat(*from, from_leaf.c_str(), &st, AT_SYMLINK_NOFOLLOW) != 0) {
            return fail(last_error("link", string(existing)));
        }
        if (S_ISLNK(st.st_mode) || S_ISDIR(st.st_mode)) {
            return errno_fail(EPERM, "link", existing);
        }
        auto to = dir_parent(*this, name, to_leaf, to_owned, "link");
        if (!to) {
            return fail(to);
        }
        if (::linkat(*from, from_leaf.c_str(), *to, to_leaf.c_str(), 0) != 0) {
            return fail(last_error("link", string(name)));
        }
        return {};
    }

    auto DirFs::open_file(const string& name, const open_mode& m) const -> expected<fs_file, error> {
        RootUse use(*this);
        if (!use) [[unlikely]] {
            return fs_fail(std::errc::bad_file_descriptor, "open_file", name);   // closed (fs::close)
        }
        int flags = O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK;
        const bool wr = m.write || m.append;
        flags |= m.read && wr ? O_RDWR : wr ? O_WRONLY : O_RDONLY;
        if (m.append) {
            flags |= O_APPEND;
        }
        if (m.create) {
            flags |= O_CREAT;
            if (m.exclusive) {
                flags |= O_EXCL;
            }
        }
        if (m.truncate) {
            flags |= O_TRUNC;
        }
        const mode_t mode = mode_t(unsigned(m.mode) & 07777);
        auto opened = [&](UniqueFd f) -> expected<fs_file, error> {
            struct ::stat st;
            if (::fstat(f.get(), &st) != 0) {
                return fail(last_error("open_file", string(name)));
            }
            if (!S_ISREG(st.st_mode)) {
                // a directory, a FIFO, a device: not a file to serve
                return errno_fail(S_ISDIR(st.st_mode) ? EISDIR : EPERM, "open_file", name);
            }
            // O_NONBLOCK kept the open of a FIFO from waiting; on a regular
            // file it changes nothing (POSIX), so it stays
            io::file handle = io::from_fd(f.release(), name);
            return FsFileAccess::make(tracked_ptr<FsFileState>(make_tracked<DiskFsFile>(handle, name, m.append)));
        };
#if defined(O_NOFOLLOW_ANY)
        // one call where no link lies on the way, the last element included
        // (O_NOFOLLOW_ANY alone: with O_NOFOLLOW the call is EINVAL); ELOOP:
        // a link somewhere, the walk below
        if (name.size() < PATH_MAX) {
            UniqueFd f(open_retry(root_fd(*this), name.c_str(), (flags & ~O_NOFOLLOW) | O_NOFOLLOW_ANY, mode));
            if (f) {
                return opened(std::move(f));
            }
            if (errno != ELOOP) {
                return errno_fail(errno, "open_file", name);
            }
            if (strict) {
                return fail(error(errc::insecure_path, "open_file", string(name)));
            }
        }
#endif
        string target = name;
        for (int attempt = 0;; ++attempt) {
            std::string leaf;
            UniqueFd owned;
            auto fd = dir_parent(*this, target, leaf, owned, "open_file");
            if (!fd) {
                return fail(fd);
            }
            UniqueFd f(open_retry(*fd, leaf.c_str(), flags, mode));
            if (!f) {
                const int e = errno;
                if (e == ELOOP && attempt == 0 && !(m.create && m.exclusive) && !strict) {
                    // the last element a link: followed within the root
                    auto r = dir_followed(*this, name, "open_file");
                    if (!r) {
                        return fail(r);
                    }
                    if (*r == target) {
                        return fail(error(errc::insecure_path, "open_file", string(name)));
                    }
                    target = *r;
                    continue;
                }
                if (e == ELOOP) {
                    return fail(error(errc::insecure_path, "open_file", string(name)));   // a link made meanwhile, or an exclusive create on one
                }
                return errno_fail(e, "open_file", name);
            }
            return opened(std::move(f));
        }
    }

    auto DirFs::set_info(string_view name, const info_change& c, bool follow_last) const -> expected<void, error> {
        RootUse use(*this);
        if (!use) [[unlikely]] {
            return fs_fail(std::errc::bad_file_descriptor, "set_info", name);   // closed (fs::close)
        }
        std::string leaf;
        UniqueFd owned;
        auto fd = dir_parent(*this, name, leaf, owned, "set_info");
        if (!fd) {
            return fail(fd);
        }
        int dir = *fd;
        if (follow_last && is_link_at(dir, leaf)) {
            if (strict) {
                return fail(error(errc::insecure_path, "set_info", string(name)));
            }
            auto r = dir_followed(*this, name, "set_info");
            if (!r) {
                return fail(r);
            }
            UniqueFd again;
            auto fd2 = dir_parent(*this, *r, leaf, again, "set_info");
            if (!fd2) {
                return fail(fd2);
            }
            owned = std::move(again);
            dir = *fd2;
            if (is_link_at(dir, leaf)) {
                return fail(error(errc::insecure_path, "set_info", string(name)));
            }
        }
        if (c.size) {
            UniqueFd f(open_retry(dir, leaf.c_str(), O_WRONLY | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK, 0));
            if (!f) {
                const int e = errno;
                return errno_fail(e == ELOOP && !follow_last ? EINVAL : e, "set_info", name);   // a link has no size to set
            }
            struct ::stat st;
            if (::fstat(f.get(), &st) != 0 || !S_ISREG(st.st_mode)) {
                return errno_fail(S_ISDIR(st.st_mode) ? EISDIR : EINVAL, "set_info", name);
            }
            if (::ftruncate(f.get(), off_t(*c.size)) != 0) {
                return fail(last_error("set_info", string(name)));
            }
        }
        if (c.mode && ::fchmodat(dir, leaf.c_str(), mode_t(unsigned(*c.mode) & 07777), AT_SYMLINK_NOFOLLOW) != 0) {
            return fail(last_error("set_info", string(name)));
        }
        if ((c.uid || c.gid) &&
            ::fchownat(dir, leaf.c_str(), c.uid ? uid_t(*c.uid) : uid_t(-1), c.gid ? gid_t(*c.gid) : gid_t(-1), AT_SYMLINK_NOFOLLOW) != 0) {
            return fail(last_error("set_info", string(name)));
        }
        if (c.accessed || c.modified) {
            struct timespec ts[2];
            auto set = [](const optional<file_time>& t, struct timespec& out) {
                if (!t) {
                    out.tv_sec = 0;
                    out.tv_nsec = UTIME_OMIT;
                    return;
                }
                const int64_t ns = t->time_since_epoch().count();
                int64_t s = ns / 1000000000;
                int64_t r = ns % 1000000000;
                if (r < 0) {
                    r += 1000000000;
                    --s;
                }
                out.tv_sec = time_t(s);
                out.tv_nsec = long(r);
            };
            set(c.accessed, ts[0]);
            set(c.modified, ts[1]);
            if (::utimensat(dir, leaf.c_str(), ts, AT_SYMLINK_NOFOLLOW) != 0) {
                return fail(last_error("set_info", string(name)));
            }
        }
        return {};
    }

    auto DirFs::rename(string_view from, string_view to, bool replace) const -> expected<void, error> {
        RootUse use(*this);
        if (!use) [[unlikely]] {
            return fs_fail(std::errc::bad_file_descriptor, "rename", from);   // closed (fs::close)
        }
        std::string from_leaf, to_leaf;
        UniqueFd from_owned, to_owned;
        auto a = dir_parent(*this, from, from_leaf, from_owned, "rename");
        if (!a) {
            return fail(a);
        }
        auto b = dir_parent(*this, to, to_leaf, to_owned, "rename");
        if (!b) {
            return fail(b);
        }
        if (!replace) {
            struct ::stat st;
            if (::fstatat(*b, to_leaf.c_str(), &st, AT_SYMLINK_NOFOLLOW) == 0) {
                return errno_fail(EEXIST, "rename", to);
            }
        }
        if (::renameat(*a, from_leaf.c_str(), *b, to_leaf.c_str()) != 0) {
            return fail(last_error("rename", string(from)));
        }
        return {};
    }

    namespace {
        // The space at a name, its last element followed as stat follows it
        // (D5 of DESIGN 997: a link out of the root is errc::insecure_path, as
        // the other methods answer, never the space of another volume); `as`
        // the name the call was given, for its errors
        expected<disk_space, error> space_of(const DirFs& d, string_view name, string_view as, bool follow) {
            std::string leaf;
            UniqueFd owned;
            auto fd = dir_parent(d, name, leaf, owned, "space");
            if (!fd) {
                return fail(error(fd.error().code(), "space", string(as)));
            }
            UniqueFd f(open_retry(*fd, leaf.c_str(), O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC, 0));
            if (!f) {
                struct ::stat st;
                if (::fstatat(*fd, leaf.c_str(), &st, AT_SYMLINK_NOFOLLOW) != 0) {
                    return fail(last_error("space", string(as)));   // not there
                }
                if (S_ISLNK(st.st_mode)) {
                    // the link followed within the root, once: a link met
                    // again was made meanwhile (refused, as dir_parent refuses one)
                    if (d.strict || !follow) {
                        return fail(error(errc::insecure_path, "space", string(as)));
                    }
                    auto rel = dir_followed(d, name, "space");
                    if (!rel) {
                        return fail(error(rel.error().code(), "space", string(as)));
                    }
                    return space_of(d, *rel, as, false);
                }
            }
            const int at = f ? f.get() : *fd;   // unreadable: its directory's
    #if defined(__APPLE__)
            struct ::statfs s;
            if (::fstatfs(at, &s) != 0) {
                return fail(last_error("space", string(as)));   // the name the caller gave, as the other errors
            }
            const uint64_t block = s.f_bsize;
    #else
            struct ::statvfs s;
            if (::fstatvfs(at, &s) != 0) {
                return fail(last_error("space", string(as)));   // the name the caller gave, as the other errors
            }
            const uint64_t block = s.f_frsize ? s.f_frsize : s.f_bsize;
    #endif
            disk_space out;
            out.total = uint64_t(s.f_blocks) * block;
            out.used = (uint64_t(s.f_blocks) - uint64_t(s.f_bfree)) * block;
            out.available = uint64_t(s.f_bavail) * block;
            return out;
        }
    }

    auto DirFs::space(string_view name) const -> expected<disk_space, error> {
        RootUse use(*this);
        if (!use) [[unlikely]] {
            return fs_fail(std::errc::bad_file_descriptor, "space", name);   // closed (fs::close)
        }
        return space_of(*this, name, name, true);
    }

    auto DirFs::mkdir(string_view name, permissions p) const -> expected<void, error> {
        RootUse use(*this);
        if (!use) [[unlikely]] {
            return fs_fail(std::errc::bad_file_descriptor, "mkdir", name);   // closed (fs::close)
        }
        std::string leaf;
        UniqueFd owned;
        auto fd = dir_parent(*this, name, leaf, owned, "mkdir");
        if (!fd) {
            return fail(fd);
        }
        if (::mkdirat(*fd, leaf.c_str(), mode_t(unsigned(p) & 07777)) != 0) {
            return fail(last_error("mkdir", string(name)));
        }
        return {};
    }

    // --- memory_fs ----------------------------------------------------------------

    auto MemoryTree::resolve(std::string_view path, bool follow_last, const char* op) const -> expected<string, error> {
        MemoryWalker w(*this, false);
        std::string out;
        if (int e = fs_walk(w, path, follow_last, out); e) {
            return errno_fail(e, op, string(path));
        }
        return string(out);
    }

    auto MemoryTree::link_free(string_view name, bool follow_last, const char* op, string& held, bool strict) const -> expected<string_view, error> {
        if (symlinks == 0) {
            return name;
        }
        if (!strict) {
            auto r = resolve(name, follow_last, op);
            if (!r) {
                return fail(r);
            }
            held = *r;
            return held.as_string_view();
        }
        // a server's view: the name walked as it is, a link on its way (or
        // at its end, followed) refused; what is missing is the call's to say
        const std::string_view n = name;
        if (n == ".") {
            return name;
        }
        const MemoryNode* at = root.get();
        for (size_t from = 0;;) {
            const size_t slash = n.find('/', from);
            const bool last = slash == std::string_view::npos;
            const std::string_view c = n.substr(from, last ? std::string_view::npos : slash - from);
            if (!at->directory) {
                return name;
            }
            auto it = at->entries.find(c);
            if (it == at->entries.end()) {
                return name;
            }
            if (it->second->symlink && (!last || follow_last)) {
                return fail(error(errc::insecure_path, op, string(name)));
            }
            if (last) {
                return name;
            }
            at = it->second.get();
            from = slash + 1;
        }
    }

    namespace {
        std::string_view node_base(std::string_view name) noexcept {
            const size_t slash = name.rfind('/');
            return slash == std::string_view::npos ? name : name.substr(slash + 1);
        }

        tracked_ptr<MemoryNode> node_entry(const MemoryNode& dir, std::string_view component) noexcept {
            auto it = dir.entries.find(component);
            return it == dir.entries.end() ? tracked_ptr<MemoryNode>() : it->second;
        }
    }

    auto MemoryFs::resolve(string_view path, bool follow_last) const -> expected<string, error> {
        std::lock_guard g(tree->lock);
        return tree->resolve(path, follow_last, "resolve");
    }

    auto MemoryFs::lstat(string_view name) const -> expected<file_info, error> {
        std::lock_guard g(tree->lock);
        string held;
        auto lf = link_free(name, false, "lstat", held);
        if (!lf) {
            return fail(lf);
        }
        auto n = tree->find(*lf);
        if (!n) {
            return fs_fail(std::errc::no_such_file_or_directory, "lstat", name);
        }
        return MemoryTree::info_of(name, *n);
    }

    auto MemoryFs::read_link(string_view name) const -> expected<string, error> {
        std::lock_guard g(tree->lock);
        string held;
        auto lf = link_free(name, false, "read_link", held);
        if (!lf) {
            return fail(lf);
        }
        auto n = tree->find(*lf);
        if (!n) {
            return fs_fail(std::errc::no_such_file_or_directory, "read_link", name);
        }
        if (!n->symlink) {
            return fs_fail(std::errc::invalid_argument, "read_link", name);
        }
        return n->target;
    }

    auto MemoryFs::symlink(const string& target, string_view name) const -> expected<void, error> {
        if (target.as_string_view().find('\0') != std::string_view::npos) {
            return fs_fail(std::errc::invalid_argument, "symlink", name);
        }
        if (target.size() > FsMaxResolved) {
            return fs_fail(std::errc::filename_too_long, "symlink", name);
        }
        std::lock_guard g(tree->lock);
        string held;
        auto lf = link_free(name, false, "symlink", held);
        if (!lf) {
            return fail(lf);
        }
        auto p = tree->parent(*lf, "symlink");
        if (!p) {
            return fail(p);
        }
        const std::string_view base = node_base(*lf);
        if (node_entry(**p, base)) {
            return fs_fail(std::errc::file_exists, "symlink", name);
        }
        MemoryTree& t = *tree;
        // the target is bytes the tree keeps, as a file's are (review c1-g1
        // R1: uncounted, 4 KB targets took a served tree past the heap)
        if (t.nodes >= t.max_nodes || target.size() > t.max_bytes - std::min(t.bytes, t.max_bytes)) {
            return fs_fail(std::errc::no_space_on_device, "symlink", name);
        }
        tracked_ptr node = make_tracked<MemoryNode>();
        node->symlink = true;
        node->target = target;
        node->mode = permissions(0777);
        node->modified = MemoryTree::now();
        node->accessed = node->modified;
        (*p)->entries.insert({string(base), node});
        ++t.nodes;
        ++t.symlinks;
        t.bytes += target.size();
        return {};
    }

    auto MemoryFs::link(string_view existing, string_view name) const -> expected<void, error> {
        std::lock_guard g(tree->lock);
        string held_from;
        auto lf_from = link_free(existing, false, "link", held_from);
        if (!lf_from) {
            return fail(lf_from);
        }
        auto n = tree->find(*lf_from);
        if (!n) {
            return fs_fail(std::errc::no_such_file_or_directory, "link", existing);
        }
        if (n->directory || n->symlink) {
            return fs_fail(std::errc::operation_not_permitted, "link", existing);
        }
        string held;
        auto lf = link_free(name, false, "link", held);
        if (!lf) {
            return fail(lf);
        }
        auto p = tree->parent(*lf, "link");
        if (!p) {
            return fail(p);
        }
        const std::string_view base = node_base(*lf);
        if (node_entry(**p, base)) {
            return fs_fail(std::errc::file_exists, "link", name);
        }
        if (tree->nodes >= tree->max_nodes) {
            return fs_fail(std::errc::no_space_on_device, "link", name);
        }
        (*p)->entries.insert({string(base), n});
        ++n->links;
        ++tree->nodes;
        return {};
    }

    auto MemoryFs::open_file(const string& name, const open_mode& m) const -> expected<fs_file, error> {
        std::lock_guard g(tree->lock);
        MemoryTree& t = *tree;
        string held;
        auto lf = link_free(name, !(m.create && m.exclusive), "open_file", held);
        if (!lf) {
            return fail(lf);
        }
        auto p = t.parent(*lf, "open_file");
        if (!p) {
            return fail(p);
        }
        const std::string_view base = node_base(*lf);
        tracked_ptr<MemoryNode> n = *lf == "." ? t.root : node_entry(**p, base);
        if (n && m.create && m.exclusive) {
            return fs_fail(std::errc::file_exists, "open_file", name);
        }
        if (!n) {
            if (!m.create) {
                return fs_fail(std::errc::no_such_file_or_directory, "open_file", name);
            }
            if (t.nodes >= t.max_nodes) {
                return fs_fail(std::errc::no_space_on_device, "open_file", name);
            }
            n = make_tracked<MemoryNode>();
            n->mode = permissions(unsigned(m.mode) & 07777);
            n->modified = MemoryTree::now();
            n->accessed = n->modified;
            (*p)->entries.insert({string(base), n});
            ++t.nodes;
        }
        if (n->directory) {
            return fs_fail(std::errc::is_a_directory, "open_file", name);
        }
        if (n->symlink) {
            return fs_fail(std::errc::too_many_symbolic_link_levels, "open_file", name);   // an exclusive create on a link
        }
        if (m.truncate && (m.write || m.append) && !n->data.empty()) {
            if (int e = memory_resize(t, *n, 0); e) {
                return errno_fail(e, "open_file", name);
            }
            n->modified = MemoryTree::now();
        }
        ++n->handles;
        return FsFileAccess::make(tracked_ptr<FsFileState>(make_tracked<MemoryFsFile>(tree, n, name, m)));
    }

    auto MemoryFs::set_info(string_view name, const info_change& c, bool follow_last) const -> expected<void, error> {
        std::lock_guard g(tree->lock);
        string held;
        auto lf = link_free(name, follow_last, "set_info", held);
        if (!lf) {
            return fail(lf);
        }
        auto n = tree->find(*lf);
        if (!n) {
            return fs_fail(std::errc::no_such_file_or_directory, "set_info", name);
        }
        if (int e = memory_set(*tree, *n, c); e) {
            return errno_fail(e, "set_info", name);
        }
        return {};
    }

    auto MemoryFs::space(string_view name) const -> expected<disk_space, error> {
        std::lock_guard g(tree->lock);
        string held;
        auto lf = link_free(name, true, "space", held);
        if (!lf) {
            return fail(lf);
        }
        if (!tree->find(*lf)) {
            return fs_fail(std::errc::no_such_file_or_directory, "space", name);
        }
        disk_space d;
        d.total = tree->max_bytes;
        d.used = tree->bytes;
        d.available = tree->max_bytes - std::min(tree->bytes, tree->max_bytes);
        return d;
    }

    // --- sub --------------------------------------------------------------------------

    auto SubFs::lstat(string_view name) const -> expected<file_info, error> {
        auto s = named(base.lstat(full(name)), name);
        if (s && name == ".") {
            s->name = string(".");
        }
        return s;
    }

    auto SubFs::read_link(string_view name) const -> expected<string, error> {
        return named(base.read_link(full(name)), name);
    }

    auto SubFs::symlink(const string& target, string_view name) const -> expected<void, error> {
        return named(base.symlink(target, full(name)), name);
    }

    auto SubFs::link(string_view existing, string_view name) const -> expected<void, error> {
        return named(base.link(full(existing), full(name)), name);
    }

    auto SubFs::open_file(const string& name, const open_mode& m) const -> expected<fs_file, error> {
        return named(base.open_file(full(name), m), name);
    }

    auto SubFs::set_info(string_view name, const info_change& c, bool follow_last) const -> expected<void, error> {
        return named(base.set_info(full(name), c, follow_last), name);
    }

    auto SubFs::rename(string_view from, string_view to, bool replace) const -> expected<void, error> {
        return named(base.rename(full(from), full(to), replace), from);
    }

    auto SubFs::space(string_view name) const -> expected<disk_space, error> {
        return named(base.space(full(name)), name);
    }

    auto SubFs::mkdir(string_view name, permissions p) const -> expected<void, error> {
        return named(base.mkdir(full(name), p), name);
    }

    auto SubFs::resolve(string_view path, bool follow_last) const -> expected<string, error> {
        return resolve_within(base, dir.as_string_view(), path, follow_last);
    }

    auto OverlayFs::resolve(string_view path, bool follow_last) const -> expected<string, error> {
        struct Use final : WalkerUse {
            const OverlayFs& o;
            const std::string_view& path;   // the call's parameter, for the call
            bool follow;
            std::string out;
            optional<error> failure;

            Use(const OverlayFs& over, const std::string_view& p, bool f) noexcept
            : o(over)
            , path(p)
            , follow(f) {
            }

            int run(FsWalker& upper) override {
                struct Lower final : WalkerUse {
                    Use& u;
                    FsWalker& upper;

                    Lower(Use& use, FsWalker& up) noexcept
                    : u(use)
                    , upper(up) {
                    }

                    int run(FsWalker& lower) override {
                        OverlayWalker w(upper, lower);
                        return fs_walk(w, u.path, u.follow, u.out);
                    }
                } lower(*this, upper);
                return with_walker(o.lower, lower, failure);
            }
        } use(*this, path, follow_last);
        const int e = with_walker(upper, use, use.failure);
        return walked(e, use.failure, "resolve", path, use.out);
    }

    // --- overlay ------------------------------------------------------------------

    auto OverlayFs::lstat(string_view name) const -> expected<file_info, error> {
        auto s = upper.lstat(name);
        if (s || !missing(s.error())) {
            return s;
        }
        return lower.lstat(name);
    }

    auto OverlayFs::read_link(string_view name) const -> expected<string, error> {
        auto s = upper.read_link(name);
        if (s || !missing(s.error())) {
            return s;
        }
        return lower.read_link(name);
    }

    auto OverlayFs::symlink(const string& target, string_view name) const -> expected<void, error> {
        if (lower.lstat(name) && !upper.lstat(name)) {
            return fs_fail(std::errc::file_exists, "symlink", name);
        }
        if (auto p = parents(name); !p) {
            return p;
        }
        return upper.symlink(target, name);
    }

    auto OverlayFs::link(string_view existing, string_view name) const -> expected<void, error> {
        if (!upper.lstat(existing) && lower.lstat(existing)) {
            return fs_fail(std::errc::read_only_file_system, "link", existing);
        }
        if (lower.lstat(name) && !upper.lstat(name)) {
            return fs_fail(std::errc::file_exists, "link", name);
        }
        if (auto p = parents(name); !p) {
            return p;
        }
        return upper.link(existing, name);
    }

    auto OverlayFs::open_file(const string& name, const open_mode& m) const -> expected<fs_file, error> {
        const bool change = m.write || m.append || m.truncate || m.create;
        if (!change) {
            auto f = upper.open_file(name, m);
            if (f || !missing(f.error())) {
                return f;
            }
            return lower.open_file(name, m);
        }
        if (!upper.stat(name) && lower.stat(name)) {
            if (m.create && m.exclusive) {
                return fs_fail(std::errc::file_exists, "open_file", name);
            }
            return fs_fail(std::errc::read_only_file_system, "open_file", name);
        }
        if (auto p = parents(name); !p) {
            return fail(p);
        }
        return upper.open_file(name, m);
    }

    auto OverlayFs::set_info(string_view name, const info_change& c, bool follow_last) const -> expected<void, error> {
        auto r = upper.set_info(name, c, follow_last);
        if (!r && missing(r.error()) && lower.lstat(name)) {
            return fs_fail(std::errc::read_only_file_system, "set_info", name);
        }
        return r;
    }

    auto OverlayFs::rename(string_view from, string_view to, bool replace) const -> expected<void, error> {
        if (!replace && (upper.lstat(to) || lower.lstat(to))) {
            return fs_fail(std::errc::file_exists, "rename", to);
        }
        return rename(from, to);
    }

    auto OverlayFs::space(string_view name) const -> expected<disk_space, error> {
        return upper.space(name);
    }

    auto OverlayFs::mkdir(string_view name, permissions p) const -> expected<void, error> {
        if (lower.stat(name) && !upper.stat(name)) {
            return fs_fail(std::errc::file_exists, "mkdir", name);
        }
        if (auto r = parents(name); !r) {
            return r;
        }
        return upper.mkdir(name, p);
    }
}

namespace sgcl::inline v1::io::detail {
    namespace {
        // The base seen through a hook (mapped_fs): every name a call takes
        // to the hook first; the base's errors named by the caller's names
        // (the mapping stays the program's). The base a strict view: a name
        // the hook gave is taken with no link on its way (resolve follows
        // them, within the mapped root)
        struct MappedFs {
        public:
            using families = sgcl::families<family::file_system>;

            io::fs base;
            function<decision<string>(fs_op, const string&)> hook;

            // The hook's decision on a name: allow (`replaced` false) or
            // replace, the name to use; deny and a throw as errors. The hook
            // takes the name as a string (its signature): a name given as a
            // view is made one, once (DESIGN 976), the string itself is used
            // as it is (open_file's)
            expected<string, error> map(fs_op op, string_view name, const char* call, bool* replaced = nullptr) const {
                return map(op, string(name), call, replaced);
            }

            expected<string, error> map(fs_op op, const string& name, const char* call, bool* replaced = nullptr) const {
                if (replaced) {
                    *replaced = false;
                }
                if (!hook) {
                    return name;
                }
                decision<string> d;
                try {
                    d = hook(op, name);
                } catch (const std::exception& x) {
                    return fail(error(std::make_error_code(std::errc::permission_denied), call, string(x.what())));
                } catch (...) {
                    return fail(error(std::make_error_code(std::errc::permission_denied), call, string("the hook threw")));
                }
                switch (d.verdict) {
                    case verdict::allow:
                        return name;
                    case verdict::deny:
                        return fail(error(std::make_error_code(std::errc::permission_denied), call, d.reason.empty() ? name : d.reason));
                    case verdict::replace:
                        if (!valid_fs_name(d.value.as_string_view())) {
                            return fail(error(errc::invalid_path, call, d.value));
                        }
                        if (replaced) {
                            *replaced = true;
                        }
                        return d.value;
                }
                return name;
            }

            // The path mapped once (DESIGN 534: the mapping first): cleaned
            // as text (".." takes the element before it, link or not), the
            // hook asked for it (fs_op::stat), then walked in the base
            // below the root the hook mapped it under (the replacement with
            // the name taken off its end; the base's root for allow) — a
            // link followed there never leaves that root. The result is
            // the caller's name; each call maps it again with its own
            // operation. A replacement that does not end with the name (a
            // rename): the cleaned name as it is, no link followed
            expected<string, error> resolve(string_view path, bool follow_last) const {
                if (!hook) {
                    return named(base.resolve(path, follow_last), path);
                }
                std::string n;
                if (int e = fs_clean(path, n); e) {
                    return errno_fail(e, "resolve", path);
                }
                bool replaced = false;
                auto m = map(fs_op::stat, std::string_view(n), "resolve", &replaced);
                if (!m) {
                    return fail(m);
                }
                std::string root(".");
                if (replaced && !fs_mapped_root(m->as_string_view(), n, root)) {
                    return string(n);
                }
                return named(resolve_within(base, root, n, follow_last), path);
            }

            template<class T>
            static expected<T, error> named(expected<T, error> r, string_view name) noexcept {
                if (!r && r.error().code() != std::errc::permission_denied) {
                    return fail(error(r.error().code(), r.error().op(), string(name)));
                }
                return r;
            }

            expected<file_info, error> stat(string_view name) const {
                auto m = map(fs_op::stat, name, "stat");
                if (!m) {
                    return fail(m);
                }
                auto s = named(base.stat(*m), name);
                if (s) {
                    s->name = name == "." ? string(".") : string(io::path::detail::base_view(name));
                }
                return s;
            }

            expected<vector<directory_entry>, error> read_dir(string_view name) const {
                auto m = map(fs_op::read_dir, name, "read_dir");
                if (!m) {
                    return fail(m);
                }
                auto entries = named(base.read_dir(*m), name);
                if (entries) {
                    for (directory_entry& e : *entries) {
                        e.path = fs_join(name, e.name);
                    }
                }
                return entries;
            }

            expected<vector<byte>, error> read_file(string_view name) const {
                auto m = map(fs_op::read, name, "read_file");
                if (!m) {
                    return fail(m);
                }
                return named(base.read_file(*m), name);
            }

            expected<io::reader, error> open(string_view name) const {
                auto m = map(fs_op::read, name, "open");
                if (!m) {
                    return fail(m);
                }
                return named(base.open(*m), name);
            }

            expected<void, error> write_file(string_view name, const slice<const byte>& data) const {
                auto m = map(fs_op::write, name, "write_file");
                if (!m) {
                    return fail(m);
                }
                return named(base.write_file(*m, data), name);
            }

            expected<void, error> mkdir(string_view name) const {
                return mkdir(name, permissions(0755));
            }

            expected<void, error> mkdir(string_view name, permissions p) const {
                auto m = map(fs_op::mkdir, name, "mkdir");
                if (!m) {
                    return fail(m);
                }
                return named(base.mkdir(*m, p), name);
            }

            expected<void, error> remove(string_view name) const {
                auto m = map(fs_op::remove, name, "remove");
                if (!m) {
                    return fail(m);
                }
                return named(base.remove(*m), name);
            }

            expected<void, error> rename(string_view from, string_view to, bool replace) const {
                auto a = map(fs_op::rename_from, from, "rename");
                if (!a) {
                    return fail(a);
                }
                auto b = map(fs_op::rename_to, to, "rename");
                if (!b) {
                    return fail(b);
                }
                return named(base.rename(*a, *b, replace), from);
            }

            expected<void, error> rename(string_view from, string_view to) const {
                return rename(from, to, true);
            }

            expected<file_info, error> lstat(string_view name) const {
                auto m = map(fs_op::stat, name, "lstat");
                if (!m) {
                    return fail(m);
                }
                auto s = named(base.lstat(*m), name);
                if (s) {
                    s->name = name == "." ? string(".") : string(io::path::detail::base_view(name));
                }
                return s;
            }

            expected<string, error> read_link(string_view name) const {
                auto m = map(fs_op::read_link, name, "read_link");
                if (!m) {
                    return fail(m);
                }
                return named(base.read_link(*m), name);
            }

            expected<void, error> symlink(const string& target, string_view name) const {
                auto m = map(fs_op::symlink, name, "symlink");
                if (!m) {
                    return fail(m);
                }
                return named(base.symlink(target, *m), name);
            }

            expected<void, error> link(string_view existing, string_view name) const {
                auto a = map(fs_op::link, existing, "link");
                if (!a) {
                    return fail(a);
                }
                auto b = map(fs_op::link, name, "link");
                if (!b) {
                    return fail(b);
                }
                return named(base.link(*a, *b), name);
            }

            expected<fs_file, error> open_file(const string& name, const open_mode& mode) const {
                const fs_op op = mode.create ? fs_op::create : (mode.write || mode.append || mode.truncate) ? fs_op::write : fs_op::read;
                auto m = map(op, name, "open_file");
                if (!m) {
                    return fail(m);
                }
                return named(base.open_file(*m, mode), name);
            }

            expected<void, error> set_info(string_view name, const info_change& c, bool follow_last) const {
                auto m = map(fs_op::set_info, name, "set_info");
                if (!m) {
                    return fail(m);
                }
                return named(base.set_info(*m, c, follow_last), name);
            }

            expected<disk_space, error> space(string_view name) const {
                auto m = map(fs_op::stat, name, "space");
                if (!m) {
                    return fail(m);
                }
                return named(base.space(*m), name);
            }

            // the base's (fs::close): the hook maps names, never the close
            expected<void, error> close() const {
                return base.close();
            }
        };
    }
}

namespace sgcl::inline v1::io {
    auto fs::resolve(string_view path, bool follow_last) const -> expected<string, error> {
        _check();
        if (_table->resolve) {
            return _table->resolve(_object, path, follow_last);
        }
        std::string out;
        if (!_table->has_links) {
            // no links: the text alone, and a look at the directory the
            // last element is in (ENOENT, ENOTDIR on the way)
            if (int e = detail::fs_clean(path, out); e) {
                return detail::errno_fail(e, "resolve", path);
            }
            const size_t slash = out.rfind('/');
            if (slash != std::string::npos) {
                auto s = _table->stat(_object, std::string_view(out).substr(0, slash));
                if (!s) {
                    return detail::fail(error(s.error().code(), "resolve", string(path)));
                }
                if (!s->is_directory()) {
                    return detail::errno_fail(ENOTDIR, "resolve", path);
                }
            }
            return string(out);
        }
        detail::TableWalker w(*_table, _object);
        const int e = detail::fs_walk(w, path, follow_last, out);
        return detail::walked(e, w.failure, "resolve", path, out);
    }

    auto fs::lstat(string_view name) const -> expected<file_info, error> {
        _check();
        if (int e = detail::fs_name_error(name); e) {
            return detail::fs_name_fail(e, "lstat", name);
        }
        return _table->lstat(_object, name);
    }

    auto fs::read_link(string_view name) const -> expected<string, error> {
        _check();
        if (int e = detail::fs_name_error(name); e) {
            return detail::fs_name_fail(e, "read_link", name);
        }
        return _table->read_link(_object, name);
    }

    auto fs::symlink(const string& target, string_view name) const -> expected<void, error> {
        _check();
        if (int e = detail::fs_changeable_error(name); e) {
            return detail::fs_name_fail(e, "symlink", name);
        }
        if (target.as_string_view().find('\0') != std::string_view::npos || target.empty()) {
            return detail::fs_fail(std::errc::invalid_argument, "symlink", name);
        }
        if (target.size() > detail::FsMaxResolved) {
            return detail::fs_fail(std::errc::filename_too_long, "symlink", name);   // as symlink(2) refuses one
        }
        return _table->symlink(_object, target, name);
    }

    auto fs::link(string_view existing, string_view name) const -> expected<void, error> {
        _check();
        if (int e = detail::fs_changeable_error(existing); e) {
            return detail::fs_name_fail(e, "link", existing);
        }
        if (int e = detail::fs_changeable_error(name); e) {
            return detail::fs_name_fail(e, "link", name);
        }
        return _table->link(_object, existing, name);
    }

    auto fs::open_file(const string& name, const open_mode& m) const -> expected<fs_file, error> {
        _check();
        if (int e = detail::fs_name_error(name); e) {
            return detail::fs_name_fail(e, "open_file", name);
        }
        return _table->open_file(_object, name, m);
    }

    auto fs::set_info(string_view name, const info_change& c, bool follow_last) const -> expected<void, error> {
        _check();
        if (int e = detail::fs_name_error(name); e) {
            return detail::fs_name_fail(e, "set_info", name);
        }
        return _table->set_info(_object, name, c, follow_last);
    }

    auto fs::rename(string_view from, string_view to, bool replace) const -> expected<void, error> {
        _check();
        if (int e = detail::fs_changeable_error(from); e) {
            return detail::fs_name_fail(e, "rename", from);
        }
        if (int e = detail::fs_changeable_error(to); e) {
            return detail::fs_name_fail(e, "rename", to);
        }
        return _table->rename_replace(_object, from, to, replace);
    }

    auto fs::mkdir(string_view name, permissions p) const -> expected<void, error> {
        _check();
        if (int e = detail::fs_changeable_error(name); e) {
            return detail::fs_name_fail(e, "mkdir", name);
        }
        return _table->mkdir_mode(_object, name, p);
    }

    auto fs::space(string_view name) const -> expected<disk_space, error> {
        _check();
        if (int e = detail::fs_name_error(name); e) {
            return detail::fs_name_fail(e, "space", name);
        }
        return _table->space(_object, name);
    }

    auto fs::close() const -> expected<void, error> {
        _check();
        if (_table->close) {
            return _table->close(_object);
        }
        return {};   // a tree that holds nothing of the system
    }

    fs mapped_fs(const fs& base, function<decision<string>(fs_op op, const string& name)> hook) {
        if (!base) {
            throw std::invalid_argument("sgcl::io::mapped_fs: an empty fs");
        }
        return fs(detail::MappedFs{detail::strict_fs(base), std::move(hook)});
    }

    fs memory_fs(const memory_fs_options& o) noexcept {
        // the defaults from the managed heap's limit (the machine's memory
        // where it has none): a quarter of it for the files' bytes
        uint64_t heap = collector::get_memory_limit();
        if (!heap) {
            heap = sgcl::detail::os::memory_limit();
        }
        if (!heap) {
            heap = uint64_t(4) << 30;
        }
        detail::MemoryFs m;
        m.tree->max_bytes = o.max_bytes ? o.max_bytes : heap / 4;
        m.tree->max_file = o.max_file ? o.max_file : heap / 4;
        m.tree->max_nodes = o.max_nodes ? o.max_nodes : std::max<uint64_t>(heap / 4096, 1);
        return fs(std::move(m));
    }

    fs overlay(const fs& upper, const fs& lower) {
        if (!upper || !lower) {
            throw std::invalid_argument("sgcl::io::overlay: an empty fs");
        }
        return fs(detail::OverlayFs{upper, lower});
    }
}

namespace sgcl::inline v1::io::detail {
    struct FsAccess {
        static const FsTable* table(const fs& f) noexcept {
            return f._table;
        }

        static void* object(const fs& f) noexcept {
            return f._object;
        }

        template<class T>
        static const T* as(const fs& f) noexcept {
            return f._table == &fs_table<T>() ? static_cast<const T*>(f._object) : nullptr;
        }
    };

    fs strict_fs(const fs& f) {
        if (const DirFs* d = FsAccess::as<DirFs>(f)) {
            if (d->strict) {
                return f;
            }
            DirFs copy = *d;
            copy.strict = true;
            return fs(std::move(copy));
        }
        if (const MemoryFs* m = FsAccess::as<MemoryFs>(f)) {
            if (m->strict) {
                return f;
            }
            MemoryFs copy = *m;
            copy.strict = true;
            return fs(std::move(copy));
        }
        if (const SubFs* s = FsAccess::as<SubFs>(f)) {
            return fs(SubFs{strict_fs(s->base), s->dir});
        }
        if (const OverlayFs* o = FsAccess::as<OverlayFs>(f)) {
            return fs(OverlayFs{strict_fs(o->upper), strict_fs(o->lower)});
        }
        return f;   // mapped_fs (its base strict already), and the trees without links
    }

    int with_walker(const fs& f, WalkerUse& use, optional<error>& failure) {
        if (const DirFs* d = FsAccess::as<DirFs>(f)) {
            RootUse in_use(*d);
            if (!in_use) [[unlikely]] {
                return EBADF;   // closed (fs::close)
            }
            DiskWalker w(root_fd(*d));
            return use.run(w);
        }
        if (const MemoryFs* m = FsAccess::as<MemoryFs>(f)) {
            MemoryWalker w(*m->tree, true);
            return use.run(w);
        }
        if (const SubFs* s = FsAccess::as<SubFs>(f)) {
            struct Below final : WalkerUse {
                WalkerUse& outer;
                std::string_view dir;

                Below(WalkerUse& o, std::string_view d) noexcept
                : outer(o)
                , dir(d) {
                }

                int run(FsWalker& inner) override {
                    RootedWalker r(inner, dir);
                    return outer.run(r);
                }
            } below(use, s->dir.as_string_view());
            return with_walker(s->base, below, failure);
        }
        if (const OverlayFs* o = FsAccess::as<OverlayFs>(f)) {
            struct Upper final : WalkerUse {
                WalkerUse& outer;
                const fs& lower;
                optional<error>& failure;

                Upper(WalkerUse& u, const fs& l, optional<error>& e) noexcept
                : outer(u)
                , lower(l)
                , failure(e) {
                }

                int run(FsWalker& upper) override {
                    struct Lower final : WalkerUse {
                        WalkerUse& outer;
                        FsWalker& upper;

                        Lower(WalkerUse& u, FsWalker& up) noexcept
                        : outer(u)
                        , upper(up) {
                        }

                        int run(FsWalker& lower) override {
                            OverlayWalker w(upper, lower);
                            return outer.run(w);
                        }
                    } l(outer, upper);
                    return with_walker(lower, l, failure);
                }
            } upper(use, o->lower, failure);
            return with_walker(o->upper, upper, failure);
        }
        TableWalker w(*FsAccess::table(f), FsAccess::object(f));
        const int e = use.run(w);
        if (e == WalkerError && w.failure) {
            failure = w.failure;
        }
        return e;
    }

    expected<string, error> resolve_within(const fs& tree, std::string_view root, string_view path, bool follow_last) {
        if (root == ".") {
            return tree.resolve(path, follow_last);
        }
        struct Use final : WalkerUse {
            std::string_view root;
            const std::string_view& path;   // the call's parameter, for the call
            bool follow;
            std::string out;

            Use(std::string_view r, const std::string_view& p, bool f) noexcept
            : root(r)
            , path(p)
            , follow(f) {
            }

            int run(FsWalker& inner) override {
                RootedWalker w(inner, root);
                return fs_walk(w, path, follow, out);
            }
        } use(root, path, follow_last);
        optional<error> failure;
        const int e = with_walker(tree, use, failure);
        return walked(e, failure, "resolve", path, use.out);
    }
}
