//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// io::fs names (io/virtual_fs.h) on any bytes: valid_fs_name against Go's
// fs.ValidPath written out here; and a memory_fs driven by the input's
// parts as names and operations, whose tree must stay a tree: every name
// listed by read_dir is stat-able and valid, under a directory that is
// one, and no operation of an invalid name reaches it.
// Built with libFuzzer (tests/fuzz/run.sh tests/io/fuzz/fs_names_fuzz.cpp) or
// replayed by the library's own driver (tests/fuzz/driver.cpp).
#include <sgcl/io/virtual_fs.h>
#include <src/io/detail/dir_walk.h>
#include <tests/fuzz/input.h>

#include <cstdint>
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

    // Go's fs.ValidPath, element by element
    bool go_valid(std::string_view name) {
        if (name == ".") {
            return true;
        }
        for (;;) {
            size_t i = 0;
            while (i < name.size() && name[i] != '/') {
                ++i;
            }
            std::string_view elem = name.substr(0, i);
            if (elem.empty() || elem == "." || elem == "..") {
                return false;
            }
            if (elem.find('\0') != std::string_view::npos) {
                return false;   // a NUL is no name of a file system here (Go's FS would refuse it at the system)
            }
            if (i == name.size()) {
                return true;
            }
            name = name.substr(i + 1);
        }
    }

    void walk(const io::fs& f, const string& dir, int depth) {
        if (dir.size() > io::detail::FsMaxResolved) {
            return;   // a directory a rename put deeper than a name reaches (ENAMETOOLONG)
        }
        auto entries = f.read_dir(dir);
        check(entries.has_value());
        for (const io::directory_entry& e : *entries) {
            check(io::detail::valid_fs_name(e.path.as_string_view()));
            auto s = f.stat(e.path);
            if (e.path.size() > io::detail::FsMaxResolved) {
                check(!s && s.error().code() == std::errc::filename_too_long);
                continue;
            }
            check(s.has_value());
            check(s->is_directory() == (e.type == io::file_type::directory));
            if (e.type == io::file_type::directory && depth < 32) {
                walk(f, e.path, depth + 1);
            }
        }
    }
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    if (size > (size_t(1) << 20)) {   // inputs up to 1 MiB (DESIGN 566 point 3: SGCL_FUZZ_MAX_LEN reaches them)
        return 0;
    }
    std::string_view in(reinterpret_cast<const char*>(data), size);
    // the parts between newlines: an operation's letter, then a name
    std::vector<std::string_view> parts;
    size_t from = 0;
    for (;;) {
        size_t nl = in.find('\n', from);
        parts.push_back(in.substr(from, nl == std::string_view::npos ? std::string_view::npos : nl - from));
        if (nl == std::string_view::npos) {
            break;
        }
        from = nl + 1;
    }
    io::fs f = io::memory_fs();
    for (std::string_view p : parts) {
        check(io::detail::valid_fs_name(p) == go_valid(p));
        if (p.empty()) {
            continue;
        }
        const char op = p[0];
        sgcl_fuzz::exact rest(p.substr(1));
        const string name(rest.view());
        const bool valid = go_valid(rest.view());
        switch (op % 6) {
            case 0: {
                auto r = f.mkdir(name);
                check(valid || r.error().code() == io::errc::invalid_path);
                break;
            }
            case 1: {
                auto r = f.write_file(name, "x");
                check(valid || r.error().code() == io::errc::invalid_path);
                break;
            }
            case 2: (void)f.remove(name); break;
            case 3: (void)f.mkdir_all(name); break;
            case 4: (void)f.rename(name, string("moved")); break;
            default: (void)f.read_file(name); break;
        }
    }
    walk(f, string("."), 0);
    return 0;
}
