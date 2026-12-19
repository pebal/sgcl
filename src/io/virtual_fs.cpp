//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/io/virtual_fs.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/sorted_map.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/io/detail/bind.h>
#include <sgcl/io/error.h>
#include <sgcl/io/fs.h>
#include <sgcl/io/fs_file.h>
#include <sgcl/io/path.h>
#include <sgcl/io/reader.h>
#include <sgcl/io/virtual_fs.h>
#include <src/io/detail/dir_walk.h>
#include <src/io/fs_file_state.h>
#include <src/io/detail/fs_server.h>
#include <src/io/detail/c_text.h>
#include <sgcl/io/detail/beneath.h>
#include <src/io/simulated_disk_state.h>   // sim_disk_here: dir_fs refused on a simulated disk
#if SGCL_SIMULATION
#include <src/sim/hooks.h>
#endif

#include <algorithm>
#include <cerrno>
#include <climits>   // IWYU pragma: keep (PATH_MAX: <limits.h> declares it on Linux and under GCC, <sys/syslimits.h> here)
#include <cstdint>
#include <cstdlib>
#include <fcntl.h>
#include <mutex>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

namespace sgcl::inline v1::io::detail {
    namespace {
        // The table of a tree that is none: every call fails with EBADF. An
        // empty fs's (its methods throw before, DESIGN 781), and, under a
        // value that is not empty, the base of a sub of an invalid name,
        // whose every call fails as fs's call with that name would:
        // invalid_path for a name the join leaves invalid, EBADF else
        constexpr FsTable NoTreeTable{
            [](void*, string_view n) -> expected<file_info, error> { return fs_fail(std::errc::bad_file_descriptor, "stat", n); },
            [](void*, string_view n) -> expected<vector<directory_entry>, error> { return fs_fail(std::errc::bad_file_descriptor, "read_dir", n); },
            [](void*, string_view n) -> expected<vector<byte>, error> { return fs_fail(std::errc::bad_file_descriptor, "read_file", n); },
            [](void*, string_view n) -> expected<io::reader, error> { return fs_fail(std::errc::bad_file_descriptor, "open", n); },
            [](void*, string_view n, const slice<const byte>&) -> expected<void, error> { return fs_fail(std::errc::bad_file_descriptor, "write_file", n); },
            [](void*, string_view n) -> expected<void, error> { return fs_fail(std::errc::bad_file_descriptor, "mkdir", n); },
            [](void*, string_view n) -> expected<void, error> { return fs_fail(std::errc::bad_file_descriptor, "remove", n); },
            [](void*, string_view a, string_view) -> expected<void, error> { return fs_fail(std::errc::bad_file_descriptor, "rename", a); },
            nullptr,
            [](void*, string_view p, bool) -> expected<string, error> { return fs_fail(std::errc::bad_file_descriptor, "resolve", p); },
            [](void*, string_view n) -> expected<file_info, error> { return fs_fail(std::errc::bad_file_descriptor, "lstat", n); },
            [](void*, string_view n) -> expected<string, error> { return fs_fail(std::errc::bad_file_descriptor, "read_link", n); },
            [](void*, const string&, string_view n) -> expected<void, error> { return fs_fail(std::errc::bad_file_descriptor, "symlink", n); },
            [](void*, string_view, string_view n) -> expected<void, error> { return fs_fail(std::errc::bad_file_descriptor, "link", n); },
            [](void*, const string& n, const open_mode&) -> expected<fs_file, error> { return fs_fail(std::errc::bad_file_descriptor, "open_file", n); },
            [](void*, string_view n, const info_change&, bool) -> expected<void, error> { return fs_fail(std::errc::bad_file_descriptor, "set_info", n); },
            [](void*, string_view a, string_view, bool) -> expected<void, error> { return fs_fail(std::errc::bad_file_descriptor, "rename", a); },
            [](void*, string_view n) -> expected<disk_space, error> { return fs_fail(std::errc::bad_file_descriptor, "space", n); },
            [](void*, string_view n, permissions) -> expected<void, error> { return fs_fail(std::errc::bad_file_descriptor, "mkdir", n); },
            nullptr,
            false};
    }

    constinit const FsTable EmptyFsTable = NoTreeTable;
}

namespace sgcl::inline v1::io {
    auto fs::read_dir(string_view name) const -> expected<vector<directory_entry>, error> {
        _check();
        if (int e = detail::fs_name_error(name); e) {
            return detail::fs_name_fail(e, "read_dir", name);
        }
        return _table->read_dir(_object, name);
    }

    auto fs::read_file(string_view name) const -> expected<vector<byte>, error> {
        _check();
        if (int e = detail::fs_name_error(name); e) {
            return detail::fs_name_fail(e, "read_file", name);
        }
        return _table->read_file(_object, name);
    }

    auto fs::read_text(string_view name) const -> expected<string, error> {
        _check();
        auto bytes = read_file(name);
        if (!bytes) {
            return detail::fail(bytes);
        }
        return string(reinterpret_cast<const char*>(bytes->data()), bytes->size());
    }

    auto fs::open(string_view name) const -> expected<io::reader, error> {
        _check();
        if (int e = detail::fs_name_error(name); e) {
            return detail::fs_name_fail(e, "open", name);
        }
        return _table->open(_object, name);
    }

    auto fs::write_file(string_view name, const slice<const byte>& data) const -> expected<void, error> {
        _check();
        if (int e = detail::fs_changeable_error(name); e) {
            return detail::fs_name_fail(e, "write_file", name);
        }
        return _table->write_file(_object, name, data);
    }


    auto fs::mkdir_all(string_view name) const -> expected<void, error> {
        _check();
        if (int e = detail::fs_name_error(name); e) {
            return detail::fs_name_fail(e, "mkdir_all", name);
        }
        if (name == ".") {
            return {};
        }
        if (_table->mkdir_all) {
            return _table->mkdir_all(_object, name);   // the file system's own walk (memory_fs)
        }
        const std::string_view n = name;
        for (size_t slash = n.find('/'); ; slash = n.find('/', slash + 1)) {
            const std::string_view part = n.substr(0, slash);
            auto s = _table->stat(_object, part);
            if (!s) {
                if (auto m = _table->mkdir(_object, part); !m && !m.error().is_exists()) {
                    return m;
                }
            } else if (!s->is_directory()) {
                return detail::fs_fail(std::errc::not_a_directory, "mkdir_all", part);
            }
            if (slash == std::string_view::npos) {
                return {};
            }
        }
    }

    auto fs::rename(string_view from, string_view to) const -> expected<void, error> {
        _check();
        if (int e = detail::fs_changeable_error(from); e) {
            return detail::fs_name_fail(e, "rename", from);
        }
        if (int e = detail::fs_changeable_error(to); e) {
            return detail::fs_name_fail(e, "rename", to);
        }
        return _table->rename(_object, from, to);
    }

    namespace detail {
        vector<byte> copy_of_bytes(const byte* p, size_t n) {
            vector<byte> out;
            if (n) {
                sgcl::detail::VectorOverwrite::resize(out, n);
                sgcl::detail::copy_bytes(out.data(), p, n);
            }
            return out;
        }

        MemoryTree::MemoryTree() {
            root = make_tracked<MemoryNode>();
            root->directory = true;
            root->mode = permissions(0755);
            root->modified = now();
            root->accessed = root->modified;
        }

        namespace {
            // The last component of a valid name other than "."
            std::string_view memory_base(std::string_view name) noexcept {
                const size_t slash = name.rfind('/');
                return slash == std::string_view::npos ? name : name.substr(slash + 1);
            }

            // The entry a node holds under a component, null when none
            tracked_ptr<MemoryNode> memory_entry(const MemoryNode& dir, std::string_view component) noexcept {
                auto it = dir.entries.find(component);
                return it == dir.entries.end() ? tracked_ptr<MemoryNode>() : it->second;
            }
        }

        auto MemoryTree::find(std::string_view name) const noexcept -> tracked_ptr<MemoryNode> {
            tracked_ptr<MemoryNode> at = root;
            if (name == ".") {
                return at;
            }
            for (size_t from = 0;;) {
                const size_t slash = name.find('/', from);
                const std::string_view component = name.substr(from, slash == std::string_view::npos ? std::string_view::npos : slash - from);
                if (!at->directory) {
                    return tracked_ptr<MemoryNode>();
                }
                at = memory_entry(*at, component);
                if (!at || slash == std::string_view::npos) {
                    return at;
                }
                from = slash + 1;
            }
        }

        auto MemoryTree::parent(string_view n, const char* op) const noexcept -> expected<tracked_ptr<MemoryNode>, error> {
            const size_t slash = n.rfind('/');
            auto p = slash == std::string_view::npos ? root : find(n.substr(0, slash));
            if (!p) {
                return fs_fail(std::errc::no_such_file_or_directory, op, n);
            }
            if (!p->directory) {
                return fs_fail(std::errc::not_a_directory, op, n);
            }
            return p;
        }

        auto MemoryFs::read_dir(string_view name) const -> expected<vector<directory_entry>, error> {
            std::lock_guard g(tree->lock);
            string held;
            auto lf = link_free(name, true, "read_dir", held);
            if (!lf) {
                return fail(lf);
            }
            auto n = tree->find(*lf);
            if (!n) {
                return fs_fail(std::errc::no_such_file_or_directory, "read_dir", name);
            }
            if (!n->directory) {
                return fs_fail(std::errc::not_a_directory, "read_dir", name);
            }
            vector<directory_entry> out;
            out.reserve(n->entries.size());
            for (const auto& [child, c] : n->entries) {
                directory_entry e;
                e.name = child;
                e.path = fs_join(name, child);
                e.type = c->directory ? file_type::directory : c->symlink ? file_type::symlink : file_type::regular;
                out.push_back(e);
            }
            return out;
        }

        auto MemoryFs::read_file(string_view name) const -> expected<vector<byte>, error> {
            std::lock_guard g(tree->lock);
            string held;
            auto lf = link_free(name, true, "read_file", held);
            if (!lf) {
                return fail(lf);
            }
            auto n = tree->find(*lf);
            if (!n) {
                return fs_fail(std::errc::no_such_file_or_directory, "read_file", name);
            }
            if (n->directory) {
                return fs_fail(std::errc::is_a_directory, "read_file", name);
            }
            return copy_of_bytes(n->data.data(), n->data.size());
        }

        auto MemoryFs::open(string_view name) const -> expected<io::reader, error> {
            slice<const byte> bytes;
            {
                std::lock_guard g(tree->lock);
                string held;
                auto lf = link_free(name, true, "open", held);
                if (!lf) {
                    return fail(lf);
                }
                auto n = tree->find(*lf);
                if (!n) {
                    return fs_fail(std::errc::no_such_file_or_directory, "open", name);
                }
                if (n->directory) {
                    return fs_fail(std::errc::is_a_directory, "open", name);
                }
                bytes = n->data.as_slice();
                n->shared = true;   // held by the reader: a write by handle copies them first (write_file gives new ones)
            }
            return io::reader(NodeBytes{bytes});
        }

        auto MemoryFs::write_file(string_view name, const slice<const byte>& data) const -> expected<void, error> {
            vector<byte> copy = copy_of_bytes(data.data(), data.size());
            std::lock_guard g(tree->lock);
            string held;
            auto lf = link_free(name, true, "write_file", held);   // a link: its target written, within the tree
            if (!lf) {
                return fail(lf);
            }
            if (*lf == ".") {
                return fs_fail(std::errc::is_a_directory, "write_file", name);   // a link to the root
            }
            auto p = tree->parent(*lf, "write_file");
            if (!p) {
                return fail(p);
            }
            const std::string_view base = memory_base(*lf);
            auto n = memory_entry(**p, base);
            if (n && n->directory) {
                return fs_fail(std::errc::is_a_directory, "write_file", name);
            }
            MemoryTree& t = *tree;
            const uint64_t size = copy.size();
            if (size > t.max_file) {
                return fs_fail(std::errc::file_too_large, "write_file", name);
            }
            const uint64_t was = n ? n->data.size() : 0;
            if (size > was && size - was > t.max_bytes - std::min(t.bytes, t.max_bytes)) {
                return fs_fail(std::errc::no_space_on_device, "write_file", name);
            }
            if (!n && t.nodes >= t.max_nodes) {
                return fs_fail(std::errc::no_space_on_device, "write_file", name);
            }
            if (n) {
                // the file itself given new bytes (its other names see them;
                // a reader of open() keeps the old ones)
                n->data = std::move(copy);
                n->shared = false;
                n->modified = MemoryTree::now();
                t.bytes = t.bytes - std::min(t.bytes, was) + size;
                return {};
            }
            tracked_ptr node = make_tracked<MemoryNode>();
            node->data = std::move(copy);
            node->modified = MemoryTree::now();
            node->accessed = node->modified;
            (*p)->entries.insert_or_assign(string(base), node);
            t.bytes += size;
            ++t.nodes;
            return {};
        }

        namespace {
            tracked_ptr<MemoryNode> memory_directory() {
                tracked_ptr node = make_tracked<MemoryNode>();
                node->directory = true;
                node->mode = permissions(0755);
                node->modified = MemoryTree::now();
                node->accessed = node->modified;
                return node;
            }
        }

        auto MemoryFs::mkdir(string_view name) const -> expected<void, error> {
            return mkdir(name, permissions(0755));
        }

        auto MemoryFs::mkdir(string_view name, permissions mode) const -> expected<void, error> {
            std::lock_guard g(tree->lock);
            string held;
            auto lf = link_free(name, false, "mkdir", held);
            if (!lf) {
                return fail(lf);
            }
            auto p = tree->parent(*lf, "mkdir");
            if (!p) {
                return fail(p);
            }
            if (memory_entry(**p, memory_base(*lf))) {
                return fs_fail(std::errc::file_exists, "mkdir", name);
            }
            if (tree->nodes >= tree->max_nodes) {
                return fs_fail(std::errc::no_space_on_device, "mkdir", name);
            }
            tracked_ptr<MemoryNode> d = memory_directory();
            d->mode = permissions(unsigned(mode) & 07777);
            (*p)->entries.insert({string(memory_base(*lf)), d});
            ++tree->nodes;
            return {};
        }

        auto MemoryFs::mkdir_all(string_view name) const -> expected<void, error> {
            std::lock_guard g(tree->lock);
            const std::string_view n = name;
            if (n == ".") {
                return {};
            }
            // a component after another from the root: a missing one made, a
            // link on the way followed within the tree (its prefix resolved;
            // a strict view refuses it), so that the directories missing
            // after a link are made too
            tracked_ptr<MemoryNode> at = tree->root;
            for (size_t from = 0;;) {
                const size_t slash = n.find('/', from);
                const size_t end = slash == std::string_view::npos ? n.size() : slash;
                const std::string_view component = n.substr(from, end - from);
                tracked_ptr<MemoryNode> next = memory_entry(*at, component);
                if (next && next->symlink) {
                    string held;
                    auto lf = link_free(n.substr(0, end), true, "mkdir_all", held);
                    if (!lf) {
                        return fail(lf);
                    }
                    next = tree->find(*lf);
                    if (!next) {
                        return fs_fail(std::errc::no_such_file_or_directory, "mkdir_all", n.substr(0, end));
                    }
                }
                if (!next) {
                    if (tree->nodes >= tree->max_nodes) {
                        return fs_fail(std::errc::no_space_on_device, "mkdir_all", n.substr(0, end));
                    }
                    next = memory_directory();
                    at->entries.insert({string(component), next});
                    ++tree->nodes;
                } else if (!next->directory) {
                    return fs_fail(std::errc::not_a_directory, "mkdir_all", n.substr(0, end));
                }
                if (slash == std::string_view::npos) {
                    return {};
                }
                at = next;
                from = slash + 1;
            }
        }

        auto MemoryFs::rename(string_view from, string_view to) const -> expected<void, error> {
            return rename(from, to, true);
        }

        auto MemoryFs::rename(string_view from_name, string_view to_name, bool replace) const -> expected<void, error> {
            std::lock_guard g(tree->lock);
            string held_from;
            auto lf_from = link_free(from_name, false, "rename", held_from);
            if (!lf_from) {
                return fail(lf_from);
            }
            string held_to;
            auto lf_to = link_free(to_name, false, "rename", held_to);
            if (!lf_to) {
                return fail(lf_to);
            }
            const std::string_view from = *lf_from;
            const std::string_view to = *lf_to;
            auto n = tree->find(from);
            if (!n) {
                return fs_fail(std::errc::no_such_file_or_directory, "rename", from_name);
            }
            if (!replace && tree->find(to)) {
                return fs_fail(std::errc::file_exists, "rename", to_name);
            }
            if (from == to) {
                return {};
            }
            if (to.size() > from.size() && to[from.size()] == '/' && to.substr(0, from.size()) == from) {
                return fs_fail(std::errc::invalid_argument, "rename", to);   // a directory into itself
            }
            auto p = tree->parent(to, "rename");
            if (!p) {
                return fail(p);
            }
            const std::string_view base = memory_base(to);
            auto old = memory_entry(**p, base);
            if (old == n) {
                return {};   // two names of one file: nothing to do (rename(2))
            }
            if (old) {
                if (old->directory != n->directory) {
                    return fs_fail(old->directory ? std::errc::is_a_directory : std::errc::not_a_directory, "rename", to_name);
                }
                if (old->directory && !old->entries.empty()) {
                    return fs_fail(std::errc::directory_not_empty, "rename", to_name);
                }
            }
            // the node and all under it moved: one entry out, one in
            auto q = tree->parent(from, "rename");
            (*q)->entries.erase(memory_base(from));
            (*p)->entries.insert_or_assign(string(base), n);
            if (old) {
                if (old->symlink && tree->symlinks > 0) {
                    --tree->symlinks;
                }
                memory_unlink(*tree, *old);
            }
            return {};
        }

        auto SubFs::read_dir(string_view name) const -> expected<vector<directory_entry>, error> {
            auto entries = named(base.read_dir(full(name)), name);
            if (entries) {
                for (directory_entry& e : *entries) {
                    e.path = fs_join(name, e.name);
                }
            }
            return entries;
        }

        auto OverlayFs::read_dir(string_view name) const -> expected<vector<directory_entry>, error> {
            auto top = upper.read_dir(name);
            if (!top && !missing(top.error())) {
                return top;
            }
            auto bottom = lower.read_dir(name);
            if (!bottom) {
                if (top) {
                    return top;
                }
                return bottom;
            }
            if (!top) {
                return bottom;
            }
            sorted_map<string, directory_entry> merged;
            for (const directory_entry& e : *bottom) {
                merged.insert_or_assign(e.name, e);
            }
            for (const directory_entry& e : *top) {
                merged.insert_or_assign(e.name, e);
            }
            vector<directory_entry> out;
            for (auto& [k, e] : merged) {
                out.push_back(e);
            }
            return out;
        }

        auto OverlayFs::read_file(string_view name) const -> expected<vector<byte>, error> {
            auto r = upper.read_file(name);
            if (r || !missing(r.error())) {
                return r;
            }
            return lower.read_file(name);
        }

        auto OverlayFs::open(string_view name) const -> expected<io::reader, error> {
            auto r = upper.open(name);
            if (r || !missing(r.error())) {
                return r;
            }
            return lower.open(name);
        }

        auto OverlayFs::parents(string_view name) const -> expected<void, error> {
            const size_t slash = name.rfind('/');
            if (slash == std::string_view::npos) {
                return {};
            }
            const std::string_view dir = name.substr(0, slash);
            if (upper.stat(dir)) {
                return {};
            }
            auto low = lower.stat(dir);
            if (!low || !low->is_directory()) {
                return {};   // the upper one's own error comes at the write
            }
            return upper.mkdir_all(dir);
        }

        auto OverlayFs::write_file(string_view name, const slice<const byte>& data) const -> expected<void, error> {
            if (auto p = parents(name); !p) {
                return p;
            }
            return upper.write_file(name, data);
        }

        auto OverlayFs::mkdir(string_view name) const -> expected<void, error> {
            if (lower.stat(name) && !upper.stat(name)) {
                return fs_fail(std::errc::file_exists, "mkdir", name);
            }
            if (auto p = parents(name); !p) {
                return p;
            }
            return upper.mkdir(name);
        }

        auto OverlayFs::rename(string_view from, string_view to) const -> expected<void, error> {
            if (!upper.stat(from) && lower.stat(from)) {
                return fs_fail(std::errc::read_only_file_system, "rename", from);
            }
            if (auto p = parents(to); !p) {
                return p;
            }
            return upper.rename(from, to);
        }

        auto EmbeddedFs::read_dir(string_view name) const -> expected<vector<directory_entry>, error> {
            auto at = find(name, "read_dir");
            if (!at) {
                return fail(at);
            }
            if (*at >= 0) {
                return fs_fail(std::errc::not_a_directory, "read_dir", name);
            }
            vector<directory_entry> out;
            const bool root = name == ".";
            std::string prefix;
            if (!root) {
                prefix.reserve(name.size() + 1);
                prefix.append(name).append(1, '/');
            }
            for (auto it = root ? index->begin() : index->lower_bound(std::string_view(prefix)); it != index->end(); ++it) {
                std::string_view k = it->first.as_string_view();
                if (k == ".") {
                    continue;
                }
                if (!root && k.substr(0, prefix.size()) != prefix) {
                    break;
                }
                if (k.substr(prefix.size()).find('/') != std::string_view::npos) {
                    continue;
                }
                directory_entry e;
                e.name = string(k.substr(prefix.size()));
                e.path = it->first;
                e.type = it->second < 0 ? file_type::directory : file_type::regular;
                out.push_back(e);
            }
            return out;
        }

        auto EmbeddedFs::read_file(string_view name) const -> expected<vector<byte>, error> {
            auto at = find(name, "read_file");
            if (!at) {
                return fail(at);
            }
            if (*at < 0) {
                return fs_fail(std::errc::is_a_directory, "read_file", name);
            }
            const embedded_file& f = files[*at];
            const byte* p = reinterpret_cast<const byte*>(f.data);
            return copy_of_bytes(p, f.size);
        }

        auto EmbeddedFs::open(string_view name) const -> expected<io::reader, error> {
            auto at = find(name, "open");
            if (!at) {
                return fail(at);
            }
            if (*at < 0) {
                return fs_fail(std::errc::is_a_directory, "open", name);
            }
            const embedded_file& f = files[*at];
            return io::reader(StaticBytes{reinterpret_cast<const byte*>(f.data), f.size});
        }
    }

    fs fs::sub(const string& dir) const {
        _check();
        if (!detail::valid_fs_name(dir.as_string_view())) {
            // every call of the result fails as this one would: a base that
            // is no tree, not an empty fs (whose calls throw, DESIGN 781)
            return fs(detail::SubFs{fs(detail::Bound{{}, const_cast<detail::FsTable*>(&detail::NoTreeTable)}, &detail::NoTreeTable), dir});
        }
        if (dir.as_string_view() == ".") {
            return *this;
        }
        return fs(detail::SubFs{*this, dir});
    }

    expected<fs, error> dir_fs(string_view root) noexcept {
        if (io::detail::nul_inside(root)) [[unlikely]] {   // the system would end it at the NUL (DESIGN 997)
            return io::detail::nul_refused("dir_fs", root);
        }
        // a tree by the root's descriptor (openat, fstatat, realpath) is
        // the real disk's: on a simulated disk it is refused, never half of
        // it on each (DESIGN 997; its page, "Not simulated")
#if SGCL_SIMULATION
        if (sim::detail::running()) [[unlikely]] {
            sim::detail::escape("io::dir_fs: a tree by descriptors bypasses the simulated disk");
        }
#endif
        if (detail::sim_disk_here()) [[unlikely]] {
            return detail::fs_fail(std::errc::not_supported, "dir_fs", root);
        }
        char resolved[PATH_MAX];
        if (!::realpath(io::detail::CText(root).c_str(), resolved)) {
            return detail::fail(last_error("dir_fs", string(root)));
        }
        auto s = io::stat(string(resolved));
        if (!s) {
            return detail::fail(error(s.error().code(), "dir_fs", string(root)));
        }
        if (!s->is_directory()) {
            return detail::fs_fail(std::errc::not_a_directory, "dir_fs", string(root));
        }
        detail::DirFs d{string(root), string(resolved)};
        d.at = make_tracked<detail::DirRoot>();
        d.at->fd = detail::beneath::openat_retry(AT_FDCWD, resolved, detail::BeneathDirectoryFlags);
        if (d.at->fd < 0) {
            return detail::fail(last_error("dir_fs", string(root)));
        }
        return fs(std::move(d));
    }

    fs embedded_fs(const embedded_file* files, size_t count) noexcept {
        detail::EmbeddedFs e;
        e.files = files;
        e.built = detail::MemoryTree::now();
        e.index = make_tracked<sorted_map<string, int64_t, detail::FsNameLess>>();
        e.index->insert({string("."), -1});
        for (size_t i = 0; i < count; ++i) {
            std::string_view n(files[i].name ? files[i].name : "");
            if (!detail::valid_fs_name(n) || n == ".") {
                continue;
            }
            for (size_t slash = n.find('/'); slash != std::string_view::npos; slash = n.find('/', slash + 1)) {
                e.index->insert({string(n.substr(0, slash)), -1});
            }
            e.index->insert_or_assign(string(n), int64_t(i));
        }
        return fs(std::move(e));
    }
}

namespace sgcl::inline v1::io {
    auto fs::stat(string_view name) const -> expected<file_info, error> {
        _check();
        if (int e = detail::fs_name_error(name); e) {
            return detail::fs_name_fail(e, "stat", name);
        }
        return _table->stat(_object, name);
    }

    auto fs::remove(string_view name) const -> expected<void, error> {
        _check();
        if (int e = detail::fs_changeable_error(name); e) {
            return detail::fs_name_fail(e, "remove", name);
        }
        return _table->remove(_object, name);
    }

    namespace detail {
        auto DirFs::path_of(string_view name, const char* op, bool follow_last) const -> expected<string, error> {
            string p = name == "." ? root : io::path::join(root, name);
            std::string_view n = name;
            // the part that has to exist resolved: all of it, or its
            // parent when the last element is not followed (lstat,
            // remove, rename) or not there yet (a file to make)
            std::string probe(p.as_string_view());
            std::string rest;
            if (!follow_last && n != ".") {
                const size_t slash = probe.rfind('/');
                rest = probe.substr(slash);
                probe.resize(slash);
            }
            char resolved[PATH_MAX];
            while (!::realpath(probe.c_str(), resolved)) {
                if (errno != ENOENT) {
                    return fail(last_error(op, string(name)));
                }
                const size_t slash = probe.rfind('/');
                if (slash == std::string::npos || probe.size() <= root.size()) {   // the root itself gone
                    return fail(last_error(op, string(name)));
                }
                rest = probe.substr(slash) + rest;
                probe.resize(slash);
            }
            std::string_view r(resolved);
            const std::string_view base = real.as_string_view();
            const bool inside = r == base || (r.size() > base.size() && r.substr(0, base.size()) == base &&
                                              (base.back() == '/' || r[base.size()] == '/'));
            if (!inside) {
                return fail(error(errc::insecure_path, op, string(name)));
            }
            return p;
        }

        auto MemoryTree::info_of(string_view name, const MemoryNode& n) noexcept -> file_info {
            file_info i;
            i.name = name == "." ? string(".") : string(io::path::detail::base_view(name));
            i.size = n.directory ? 0 : n.symlink ? n.target.size() : n.data.size();
            i.type = n.directory ? file_type::directory : n.symlink ? file_type::symlink : file_type::regular;
            i.mode = n.mode;
            i.modified = n.modified;
            i.accessed = n.accessed;
            i.links = n.links ? n.links : 1;
            i.uid = n.uid;
            i.gid = n.gid;
            return i;
        }

        auto MemoryFs::stat(string_view name) const -> expected<file_info, error> {
            std::lock_guard g(tree->lock);
            string held;
            auto lf = link_free(name, true, "stat", held);
            if (!lf) {
                return fail(lf);
            }
            auto n = tree->find(*lf);
            if (!n) {
                return fs_fail(std::errc::no_such_file_or_directory, "stat", name);
            }
            return MemoryTree::info_of(name, *n);
        }

        auto MemoryFs::remove(string_view name) const -> expected<void, error> {
            std::lock_guard g(tree->lock);
            string held;
            auto lf = link_free(name, false, "remove", held);
            if (!lf) {
                return fail(lf);
            }
            auto n = tree->find(*lf);
            if (!n) {
                return fs_fail(std::errc::no_such_file_or_directory, "remove", name);
            }
            if (n->directory && !n->entries.empty()) {
                return fs_fail(std::errc::directory_not_empty, "remove", name);
            }
            if (n == tree->root) {
                return fs_fail(std::errc::device_or_resource_busy, "remove", name);
            }
            auto p = tree->parent(*lf, "remove");
            (*p)->entries.erase(memory_base(*lf));
            if (n->symlink && tree->symlinks > 0) {
                --tree->symlinks;
            }
            memory_unlink(*tree, *n);
            return {};
        }

        auto SubFs::stat(string_view name) const -> expected<file_info, error> {
            auto s = named(base.stat(full(name)), name);
            if (s && name == ".") {
                s->name = string(".");
            }
            return s;
        }

        auto SubFs::remove(string_view name) const -> expected<void, error> {
            return named(base.remove(full(name)), name);
        }

        auto SubFs::close() const -> expected<void, error> {
            return base.close();
        }

        auto OverlayFs::close() const -> expected<void, error> {
            auto u = upper.close();
            auto l = lower.close();
            return u ? l : u;
        }

        auto OverlayFs::stat(string_view name) const -> expected<file_info, error> {
            auto s = upper.stat(name);
            if (s || !missing(s.error())) {
                return s;
            }
            return lower.stat(name);
        }

        auto OverlayFs::remove(string_view name) const -> expected<void, error> {
            auto r = upper.remove(name);
            if (!r && missing(r.error()) && lower.stat(name)) {
                return fs_fail(std::errc::read_only_file_system, "remove", name);
            }
            return r;
        }

        auto EmbeddedFs::find(string_view name, const char* op) const noexcept -> expected<int64_t, error> {
            auto it = index->find(name);
            if (it == index->end()) {
                return fs_fail(std::errc::no_such_file_or_directory, op, name);
            }
            return it->second;
        }

        auto EmbeddedFs::stat(string_view name) const -> expected<file_info, error> {
            auto at = find(name, "stat");
            if (!at) {
                return fail(at);
            }
            file_info i;
            i.name = name == "." ? string(".") : string(io::path::detail::base_view(name));
            i.type = *at < 0 ? file_type::directory : file_type::regular;
            i.size = *at < 0 ? 0 : files[*at].size;
            i.mode = *at < 0 ? permissions(0555) : permissions(0444);
            i.modified = built;
            i.links = 1;
            return i;
        }
    }
}

namespace sgcl::inline v1::io {
    namespace detail {
        int fs_name_error(std::string_view name) noexcept {
            if (name == ".") {
                return 0;
            }
            if (name.empty()) {
                return EINVAL;
            }
            bool long_part = false;
            size_t at = 0;
            for (;;) {
                const size_t slash = name.find('/', at);
                const std::string_view e = name.substr(at, slash == std::string_view::npos ? std::string_view::npos : slash - at);
                if (e.empty() || e == "." || e == ".." || e.find('\0') != std::string_view::npos) {
                    return EINVAL;
                }
                long_part |= e.size() > FsMaxComponent;
                if (slash == std::string_view::npos) {
                    return long_part || name.size() > FsMaxResolved ? ENAMETOOLONG : 0;
                }
                at = slash + 1;
            }
        }

        int fs_changeable_error(std::string_view name) noexcept {
            return name == "." ? EINVAL : fs_name_error(name);
        }

        unexpected<error> fs_name_fail(int e, const char* op, string_view name) noexcept {
            if (e == ENAMETOOLONG) {
                return fs_fail(std::errc::filename_too_long, op, name);
            }
            return fail(error(errc::invalid_path, op, string(name)));
        }

        bool valid_fs_name(std::string_view name) noexcept {
            return fs_name_error(name) != EINVAL;
        }

        namespace {
            // "a/b" made once, at its size
            string joined(std::string_view a, std::string_view b) noexcept {
                return sgcl::detail::StringAccess::filled<string>(a.size() + 1 + b.size(), [&](char* out) {
                    sgcl::detail::copy_bytes(out, a.data(), a.size());
                    out[a.size()] = '/';
                    sgcl::detail::copy_bytes(out + a.size() + 1, b.data(), b.size());
                });
            }
        }

        string fs_join(string_view dir, const string& name) noexcept {
            if (dir == ".") {
                return name;
            }
            if (name.as_string_view() == ".") {
                return string(dir);
            }
            return joined(dir, name.as_string_view());
        }

        string fs_under(const string& dir, string_view name) noexcept {
            if (dir.as_string_view() == ".") {
                return string(name);
            }
            if (name == ".") {
                return dir;
            }
            return joined(dir.as_string_view(), name);
        }
    }
}
