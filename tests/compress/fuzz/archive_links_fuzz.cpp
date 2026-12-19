//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The text checks of the links of one archive (compress/detail/files.h,
// ArchiveLinks; DESIGN 540, P2) against a model that resolves them as the
// kernel would, on any bytes, without a disk. The input is a list of
// entries, one per line: the first byte the kind ('s' a symbolic link, 'h' a
// hard link, anything else a plain name), then the name, and for a link
// 0xFF and the target. The entries are taken as tar's extraction takes
// them: each name local (is_local_path), a symbolic link's target local
// from its directory (link_stays_inside), a hard link's target local; the
// rest is left out. Then ArchiveLinks decides: no name goes through a
// symbolic link (through_link) and no link escapes (escaping).
//
// The model, where ArchiveLinks accepts: every symbolic link's target and
// every hard link's target resolved from where it starts, each part that
// names a symbolic link of the archive replaced by that link's target
// (from the link's own directory), 40 replacements at most (a loop is no
// escape); a ".." above the start is an escape, and a hard link that
// resolves to a symbolic link's name is one too. An accepted list the model
// finds an escape in aborts. beneath_parts is checked beside it against
// std::filesystem's lexical normalization. And tar's way of checking in one
// reading (each name against the links before it, through_link; each
// symbolic link against the names before it, name and named_through) must
// refuse a name exactly when the check of every name against every link
// does: no order of the list lets a name through.
//
//   tests/fuzz/run.sh tests/compress/fuzz/archive_links_fuzz.cpp 300
//
// Seeds: seeds/archive_links/, link_through_its_own_name (a link "d/l//.."
// that is d and goes through d: run 4's crash), the audit's chains (a -> ., t -> a/..; d/l ->
// .., x -> d/l/../..; the late order x -> b/.., b -> a, a -> .) and links
// that stay inside.
#include <sgcl/compress/detail/files.h>
#include <tests/fuzz/input.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace {
    void check(bool ok, const char* what, std::string_view a, std::string_view b = {}) {
        if (!ok) {
            std::fprintf(stderr, "archive_links_fuzz: %s: \"%.*s\" \"%.*s\"\n", what, int(a.size()), a.data(), int(b.size()), b.data());
            std::abort();
        }
    }

    struct Entry {
        char kind;
        std::string name;
        std::string target;
    };

    std::vector<std::string> split(std::string_view p) {
        std::vector<std::string> out;
        while (!p.empty()) {
            const auto slash = p.find('/');
            out.emplace_back(p.substr(0, slash));
            p.remove_prefix(slash == std::string_view::npos ? p.size() : slash + 1);
        }
        return out;
    }

    std::string join(const std::vector<std::string>& parts) {
        std::string out;
        for (const auto& p : parts) {
            if (!out.empty()) {
                out += '/';
            }
            out += p;
        }
        return out;
    }

    // The name cleaned as a link of the archive is known by
    std::string clean(std::string_view name) {
        std::vector<std::string> at;
        for (auto& p : split(name)) {
            if (p.empty() || p == ".") {
                continue;
            }
            if (p == "..") {
                if (!at.empty()) {
                    at.pop_back();
                }
                continue;
            }
            at.push_back(p);
        }
        return join(at);
    }

    struct Model {
        std::vector<std::pair<std::string, std::string>> symlinks;   // cleaned name, target

        const std::string* target_of(const std::string& name) const {
            for (auto it = symlinks.rbegin(); it != symlinks.rend(); ++it) {   // the last of one name is the one on disk
                if (it->first == name) {
                    return &it->second;
                }
            }
            return nullptr;
        }

        // Resolves `path` from the directory `start`: false on an escape;
        // `last` the cleaned name it ends at
        bool resolve(std::vector<std::string> at, std::string_view path, std::string& last) const {
            std::vector<std::string> rest = split(path);
            std::reverse(rest.begin(), rest.end());
            int replaced = 0;
            while (!rest.empty()) {
                std::string part = std::move(rest.back());
                rest.pop_back();
                if (part.empty() || part == ".") {
                    continue;
                }
                if (part == "..") {
                    if (at.empty()) {
                        return false;
                    }
                    at.pop_back();
                    continue;
                }
                at.push_back(part);
                if (const std::string* t = target_of(join(at))) {
                    if (++replaced > 40) {
                        last.clear();
                        return true;   // a loop: no place, no escape
                    }
                    at.pop_back();
                    if (!t->empty() && (*t)[0] == '/') {
                        return false;
                    }
                    auto more = split(*t);
                    rest.insert(rest.end(), more.rbegin(), more.rend());
                }
            }
            last = join(at);
            return true;
        }
    };

    void check_parts(std::string_view rel) {
        std::vector<std::string_view> parts;
        const bool ok = sgcl::io::detail::beneath_parts(rel, parts);
        check(ok == sgcl::io::detail::is_local_path(rel) || rel.empty() || rel == ".", "beneath_parts and is_local_path disagree", rel);
        if (!ok || rel.find('\0') != std::string_view::npos) {
            return;
        }
        std::string normal = std::filesystem::path(std::string(rel)).lexically_normal().generic_string();
        while (!normal.empty() && normal.back() == '/') {
            normal.pop_back();
        }
        if (normal == ".") {
            normal.clear();
        }
        std::string joined;
        for (auto p : parts) {
            if (!joined.empty()) {
                joined += '/';
            }
            joined.append(p);
        }
        check(joined == normal, "beneath_parts differs from the lexical normalization", rel, joined);
    }
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    const std::string_view in(reinterpret_cast<const char*>(data), size);
    std::vector<Entry> entries;
    size_t at = 0;
    while (at < in.size() && entries.size() < 64) {
        auto end = in.find('\n', at);
        if (end == std::string_view::npos) {
            end = in.size();
        }
        const std::string_view line = in.substr(at, end - at);
        at = end + 1;
        if (line.empty()) {
            continue;
        }
        Entry e{line[0], {}, {}};
        const std::string_view body = line.substr(1);
        const auto cut = body.find('\xFF');
        e.name = std::string(body.substr(0, cut));
        if (cut != std::string_view::npos) {
            e.target = std::string(body.substr(cut + 1));
        }
        check_parts(sgcl_fuzz::exact(e.name).view());
        entries.push_back(std::move(e));
    }
    // what the extraction takes
    sgcl::compress::detail::ArchiveLinks links;
    sgcl::compress::detail::ArchiveLinks in_order;   // tar's first pass: one reading
    bool refused_in_order = false;
    Model model;
    std::vector<const Entry*> taken;
    for (const auto& e : entries) {
        std::string_view name = e.name;
        while (!name.empty() && name.back() == '/') {
            name.remove_suffix(1);
        }
        if (!sgcl::io::detail::is_local_path(e.name) || clean(name).empty()) {
            continue;
        }
        if (e.kind == 's') {
            if (!sgcl::io::detail::link_stays_inside(name, e.target)) {
                continue;
            }
            links.symlink(name, e.target);
            model.symlinks.emplace_back(clean(name), e.target);
        } else if (e.kind == 'h') {
            if (!sgcl::io::detail::is_local_path(e.target)) {
                continue;
            }
            links.hardlink(name, e.target);
        }
        // the entry's own name first: a link's name may go through the link
        // itself ("d/l/.." is the link d), as the complete check sees it
        refused_in_order = refused_in_order || in_order.through_link(e.name);
        in_order.name(e.name);
        refused_in_order = refused_in_order || (e.kind == 's' && in_order.named_through(name));
        if (e.kind == 's') {
            in_order.symlink(name, e.target);
        }
        taken.push_back(&e);
    }
    bool refused = false;
    for (const Entry* e : taken) {
        std::string_view name = e->name;
        while (!name.empty() && name.back() == '/') {
            name.remove_suffix(1);
        }
        refused = refused || links.through_link(name);
    }
    check(refused == refused_in_order, refused ? "a name through a link the one reading let through" : "a name the one reading refused goes through no link",
          taken.empty() ? std::string_view() : std::string_view(taken.back()->name));
    if (refused) {
        return 0;   // refused
    }
    if (links.escaping()) {
        return 0;   // refused
    }
    // accepted: the model must find no escape
    std::set<std::string> symlink_names;
    for (const auto& [n, t] : model.symlinks) {
        symlink_names.insert(n);
    }
    for (const Entry* e : taken) {
        std::string_view name = e->name;
        while (!name.empty() && name.back() == '/') {
            name.remove_suffix(1);
        }
        std::string last;
        if (e->kind == 's') {
            auto dir = split(clean(name));
            dir.pop_back();
            check(model.resolve(dir, e->target, last), "an accepted symbolic link resolves out of the directory", e->name, e->target);
        } else if (e->kind == 'h') {
            check(model.resolve({}, e->target, last), "an accepted hard link's target resolves out of the directory", e->name, e->target);
            check(!symlink_names.count(clean(e->target)), "an accepted hard link names a symbolic link", e->name, e->target);
        }
    }
    return 0;
}
