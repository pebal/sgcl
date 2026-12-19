//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// io::fs::resolve (DESIGN 625, the chroot rule) on any tree and any paths: a
// memory_fs built from the input's lines (directories, files, links with
// any targets), then paths resolved, following the last element or not.
// What must hold:
//   - a result is a valid name of the tree (never "..", never absolute);
//   - memory_fs's own walk, the generic walk over lstat and read_link (a
//     file system of the harness's, walked by names: the same, or its
//     bound of names joined, ENAMETOOLONG), the overlay's walk of both trees
//     at once (an empty upper one) and a model written here (the path
//     rewritten link by link, the tree read back from the memory_fs) agree
//     on every path: the same name or the same error;
//   - with the first byte's bit 0, a small tree (40 lines, names of 64
//     bytes) is made on the disk too, in a temporary directory, and dir_fs's
//     walk by descriptors agrees with the others (the disk's own limits —
//     a link's target under 1024 bytes on macOS — kept by the input's
//     mapping).
// Lines: "d<name>" a directory (with its parents), "f<name>" a file,
// "l<target>|<name>" a link, "r<path>" / "n<path>" a resolve following the
// last element or not, "R<raw path>" a resolve of the line's bytes as they
// are (NUL, any byte; memory only). A name's bytes are mapped onto "abcd",
// '/' and '.' kept, so that the lines meet each other's names.
#include <sgcl/io/file.h>
#include <sgcl/io/virtual_fs.h>
#include <src/io/detail/dir_walk.h>
#include <tests/fuzz/input.h>

#include <cerrno>
#include <cstdint>
#include <cstdlib>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace {
    using namespace sgcl;

    void check(bool ok) {
        if (!ok) {
            __builtin_trap();
        }
    }

    // A file system of the program's with links: fs::resolve walks it by
    // names (lstat and read_link of each prefix). Membership is nominal
    // (MIXINS.md §2): without its families line io::fs does not take it
    struct ByNames {
        using families = sgcl::families<io::family::file_system>;

        io::fs in;

        expected<io::file_info, io::error> stat(std::string_view n) const { return in.stat(n); }
        expected<vector<io::directory_entry>, io::error> read_dir(std::string_view n) const { return in.read_dir(n); }
        expected<vector<byte>, io::error> read_file(std::string_view n) const { return in.read_file(n); }
        expected<io::file_info, io::error> lstat(std::string_view n) const { return in.lstat(n); }
        expected<string, io::error> read_link(std::string_view n) const { return in.read_link(n); }
    };

    std::string mapped(std::string_view s) {
        std::string out(s);
        for (char& c : out) {
            if (c != '/' && c != '.') {
                c = char('a' + (uint8_t(c) % 4));
            }
        }
        return out;
    }

    // The tree as the model holds it: each name's kind and a link's target
    struct Node {
        char kind;            // 'd', 'f', 'l'
        std::string target;
    };

    using Model = std::map<std::string, Node>;

    std::vector<std::string> split(std::string_view p) {
        std::vector<std::string> out;
        size_t from = 0;
        while (from <= p.size()) {
            size_t slash = p.find('/', from);
            if (slash == std::string_view::npos) {
                slash = p.size();
            }
            if (slash > from) {
                out.emplace_back(p.substr(from, slash - from));
            }
            from = slash + 1;
        }
        return out;
    }

    std::string join(const std::vector<std::string>& parts) {
        std::string out;
        for (const auto& p : parts) {
            out += (out.empty() ? "" : "/") + p;
        }
        return out;
    }

    // Whether an element of a text is longer than NAME_MAX
    bool long_element(std::string_view p) {
        for (const auto& c : split(p)) {
            if (c.size() > io::detail::FsMaxComponent) {
                return true;
            }
        }
        return false;
    }

    // The chroot rule as the sketch states it (1c-g1-fs.md §1), by
    // rewriting: the components still to walk are a list, a link's target
    // put in place of the link at its front; a path, or what a link leaves
    // to walk, past FsMaxResolved bytes or with an element past 255 bytes
    // ENAMETOOLONG (what the system refuses, review c1-g1 R2)
    std::string model_resolve(const Model& tree, std::string_view path, bool follow_last) {
        if (path.find('\0') != std::string_view::npos) {
            return "errno " + std::to_string(EINVAL);
        }
        if (path.size() > io::detail::FsMaxResolved || long_element(path)) {
            return "errno " + std::to_string(ENAMETOOLONG);
        }
        std::vector<std::string> rest = split(path);
        std::vector<std::string> cur;
        int links = 0;
        size_t steps = 0;
        size_t at = 0;
        while (at < rest.size()) {
            std::string c = rest[at++];
            if (c == ".") {
                continue;
            }
            if (++steps > io::detail::FsWalkSteps) {   // the components a walk takes at most
                return "errno " + std::to_string(ELOOP);
            }
            if (c == "..") {
                if (!cur.empty()) {
                    cur.pop_back();
                }
                continue;
            }
            const bool last = at == rest.size();
            cur.push_back(c);
            if (last && !follow_last) {
                break;
            }
            auto it = tree.find(join(cur));
            if (it == tree.end()) {
                if (!last) {
                    return "errno " + std::to_string(ENOENT);
                }
                break;
            }
            if (it->second.kind == 'l') {
                if (++links > 40) {
                    return "errno " + std::to_string(ELOOP);
                }
                cur.pop_back();
                const std::string& t = it->second.target;
                if (!t.empty() && t[0] == '/') {
                    cur.clear();
                }
                size_t bytes = join(cur).size() + t.size();
                for (size_t i = at; i < rest.size(); ++i) {
                    bytes += rest[i].size() + 1;
                }
                if (bytes > io::detail::FsMaxResolved || long_element(t)) {
                    return "errno " + std::to_string(ENAMETOOLONG);
                }
                std::vector<std::string> next = split(t);
                next.insert(next.end(), rest.begin() + std::ptrdiff_t(at), rest.end());
                rest = std::move(next);
                at = 0;
                continue;
            }
            if (it->second.kind == 'f' && !last) {
                return "errno " + std::to_string(ENOTDIR);
            }
            if (it->second.kind == 'f') {
                break;
            }
        }
        return cur.empty() ? std::string(".") : join(cur);
    }

    std::string got(const io::fs& f, std::string_view p, bool follow) {
        auto r = f.resolve(p, follow);   // a view: a raw query reads the input's own bytes, exactly
        if (r) {
            check(io::detail::valid_fs_name(r->as_string_view()));
            return std::string(r->as_string_view());
        }
        const auto c = r.error().code();
        return "errno " + std::to_string(c.value());
    }

    // The memory tree read back (links not followed), by an explicit stack
    void read_back(const io::fs& f, Model& out) {
        std::vector<std::string> todo = {"."};
        while (!todo.empty()) {
            const std::string dir = todo.back();
            todo.pop_back();
            auto entries = f.read_dir(dir);
            check(entries.has_value());
            for (const io::directory_entry& e : *entries) {
                const std::string name(e.path.as_string_view());
                auto s = f.lstat(e.path);
                check(s.has_value());
                if (s->is_symlink()) {
                    auto t = f.read_link(e.path);
                    check(t.has_value());
                    out[name] = Node{'l', std::string(t->as_string_view())};
                } else if (s->is_directory()) {
                    out[name] = Node{'d', {}};
                    todo.push_back(name);
                } else {
                    out[name] = Node{'f', {}};
                }
            }
        }
    }
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    if (size < 1 || size > (size_t(1) << 20)) {
        return 0;
    }
    const bool disk = data[0] & 1;
    std::string_view in(reinterpret_cast<const char*>(data + 1), size - 1);
    io::fs mem = io::memory_fs();
    // A query's path: a mapped one its own string, a raw one ('R') a view
    // of libFuzzer's buffer itself, passed to resolve as it lies (a read
    // past the line's bytes would leave the input's allocation)
    struct Query {
        char op;
        std::string mapped;
        std::string_view raw;

        std::string_view path() const noexcept {
            return op == 'R' ? raw : std::string_view(mapped);
        }
    };
    std::vector<Query> queries;
    size_t lines = 0;
    bool small = true;
    for (size_t from = 0; from < in.size() && lines < 4096;) {
        size_t nl = in.find('\n', from);
        const std::string_view line = in.substr(from, nl == std::string_view::npos ? std::string_view::npos : nl - from);
        from = nl == std::string_view::npos ? in.size() : nl + 1;
        ++lines;
        if (line.empty()) {
            continue;
        }
        const char op = line[0];
        const std::string_view rest = line.substr(1, 256);
        if (rest.size() > 64) {
            small = false;
        }
        if (op == 'd') {
            (void)mem.mkdir_all(mapped(rest));
        } else if (op == 'f') {
            const std::string n = mapped(rest);
            const size_t slash = n.rfind('/');
            if (slash != std::string::npos) {
                (void)mem.mkdir_all(std::string_view(n).substr(0, slash));
            }
            (void)mem.write_file(n, "x");
        } else if (op == 'l') {
            const size_t bar = rest.find('|');
            if (bar != std::string_view::npos && bar > 0) {
                (void)mem.symlink(string(mapped(rest.substr(0, bar))), mapped(rest.substr(bar + 1)));   // the target kept: a string
            }
        } else if (op == 'r' || op == 'n') {
            queries.push_back(Query{op, mapped(rest), {}});
        } else if (op == 'R') {
            queries.push_back(Query{op, {}, line.substr(1)});
        }
    }
    Model model;
    read_back(mem, model);
    io::fs generic = io::fs(ByNames{mem});   // the walk over lstat and read_link
    io::fs over = io::overlay(io::memory_fs(), mem);
    const std::string too_long = "errno " + std::to_string(ENAMETOOLONG);
    for (const Query& q : queries) {
        const char op = q.op;
        const std::string_view p = q.path();
        const bool follow = op != 'n';
        const std::string a = got(mem, p, follow);
        const std::string g = got(generic, p, follow);
        check(a == g || g == too_long);
        check(a == got(over, p, follow));
        check(a == model_resolve(model, p, follow));
    }
    if (disk && small && lines <= 40) {
        const char* tmp = std::getenv("TMPDIR");
        auto dir = io::make_temp_dir(string(tmp && *tmp ? tmp : "/tmp"), "sgcl-fz-resolve-*");
        if (dir) {
            auto d = io::dir_fs(*dir);
            if (d) {
                // the tree made on the disk: directories first (the map's
                // order puts a directory before what is under it), links last
                for (const auto& [name, node] : model) {
                    if (node.kind == 'd') {
                        (void)d->mkdir(name);
                    } else if (node.kind == 'f') {
                        (void)d->write_file(name, "x");
                    }
                }
                bool made = true;
                for (const auto& [name, node] : model) {
                    if (node.kind == 'l' && !d->symlink(string(node.target), name)) {
                        made = false;   // a target the disk takes not (past its length)
                    }
                }
                for (const Query& q : queries) {
                    if (made && q.op != 'R') {
                        const bool follow = q.op != 'n';
                        check(got(mem, q.path(), follow) == got(*d, q.path(), follow));
                    }
                }
            }
            (void)io::remove_all(*dir);
        }
    }
    return 0;
}
