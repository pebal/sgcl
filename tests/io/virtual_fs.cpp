//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// io::fs, the file system as a value: dir_fs confined to its root (by the
// names and by the links), memory_fs, sub, overlay, embedded_fs, and a
// file system of the test's own through req::file_system; the same
// operations checked on each where they apply.
#if !defined(_WIN32)

#include <tests/types.h>
#include <tests/common/temp_dir.h>
#include <tests/common/linearity.h>
#include <tests/common/memory_meter.h>

#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

namespace {
    namespace io = sgcl::io;
    namespace async = sgcl::async;
    using sgcl::string;
    using sgcl::vector;

    std::string names(const sgcl::expected<vector<io::directory_entry>, io::error>& entries) {
        if (!entries) {
            return "<" + std::string(entries.error().message().as_string_view()) + ">";
        }
        std::string out;
        for (const io::directory_entry& e : *entries) {
            out += (out.empty() ? "" : " ") + std::string(e.name.as_string_view()) + (e.type == io::file_type::directory ? "/" : "");
        }
        return out;
    }

    std::string paths(const sgcl::expected<vector<io::directory_entry>, io::error>& entries) {
        std::string out;
        if (entries) {
            for (const io::directory_entry& e : *entries) {
                out += (out.empty() ? "" : " ") + std::string(e.path.as_string_view());
            }
        }
        return out;
    }

    std::string text(const io::fs& f, const char* name) {
        auto t = f.read_text(name);
        return t ? std::string(t->as_string_view()) : "<" + std::string(t.error().message().as_string_view()) + ">";
    }

    // What every writable file system does the same
    void writable(const io::fs& f) {
        ASSERT_TRUE(f.mkdir("docs"));
        ASSERT_TRUE(f.write_file("docs/a.txt", "alpha"));
        ASSERT_TRUE(f.write_file("docs/b.txt", string("beta")));
        sgcl::vector<sgcl::byte> bytes = {sgcl::byte(0), sgcl::byte(255)};
        ASSERT_TRUE(f.write_file("bin", bytes));
        EXPECT_EQ(names(f.read_dir(".")), "bin docs/");
        EXPECT_EQ(names(f.read_dir("docs")), "a.txt b.txt");
        EXPECT_EQ(paths(f.read_dir("docs")), "docs/a.txt docs/b.txt");
        EXPECT_EQ(text(f, "docs/a.txt"), "alpha");
        EXPECT_EQ(f.read_file("bin").value(), bytes);
        auto s = f.stat("docs/b.txt");
        ASSERT_TRUE(s);
        EXPECT_EQ(s->name, "b.txt");
        EXPECT_EQ(s->size, 4u);
        EXPECT_TRUE(s->is_regular());
        EXPECT_TRUE(f.stat("docs").value().is_directory());
        EXPECT_TRUE(f.stat(".").value().is_directory());
        EXPECT_TRUE(f.exists("docs/a.txt"));
        EXPECT_FALSE(f.exists("docs/c.txt"));
        // a reader of a file
        auto r = f.open("docs/a.txt");
        ASSERT_TRUE(r);
        EXPECT_EQ(io::read_all_text(*r).value(), "alpha");
        // replace, rename, remove
        ASSERT_TRUE(f.write_file("docs/a.txt", "again"));
        EXPECT_EQ(text(f, "docs/a.txt"), "again");
        ASSERT_TRUE(f.rename("docs/a.txt", "docs/c.txt"));
        EXPECT_FALSE(f.exists("docs/a.txt"));
        EXPECT_EQ(text(f, "docs/c.txt"), "again");
        ASSERT_TRUE(f.mkdir_all("x/y/z"));
        EXPECT_TRUE(f.stat("x/y/z").value().is_directory());
        ASSERT_TRUE(f.mkdir_all("x/y"));   // there already
        EXPECT_EQ(f.mkdir_all("bin/no").error().code(), std::errc::not_a_directory);
        ASSERT_TRUE(f.rename("x", "w"));
        EXPECT_TRUE(f.stat("w/y/z").value().is_directory());
        EXPECT_FALSE(f.exists("x/y"));
        auto busy = f.remove("docs");
        ASSERT_FALSE(busy);
        EXPECT_EQ(busy.error().code(), std::errc::directory_not_empty);
        ASSERT_TRUE(f.remove("docs/b.txt"));
        ASSERT_TRUE(f.remove("docs/c.txt"));
        ASSERT_TRUE(f.remove("docs"));
        EXPECT_FALSE(f.exists("docs"));
        // the failures
        EXPECT_TRUE(f.read_file("missing").error().is_not_found());
        EXPECT_TRUE(f.stat("missing/deeper").error().is_not_found());
        EXPECT_TRUE(f.write_file("missing/file", "x").error().is_not_found());
        EXPECT_TRUE(f.mkdir("bin").error().is_exists());
        EXPECT_EQ(f.read_dir("bin").error().code(), std::errc::not_a_directory);
        EXPECT_TRUE(f.remove("missing").error().is_not_found());
        EXPECT_EQ(f.read_file("missing").error().op(), "read_file");
        EXPECT_EQ(f.read_file("missing").error().path(), "missing");
    }
}

TEST(IoVirtualFs_Tests, InvalidNames) {
    io::fs f = io::memory_fs();
    for (const char* bad : {"", "/", "/abs", "a/", "a//b", "./a", "a/.", "a/../b", "..", "../x", "a/..", "x\\0"}) {
        std::string n(bad);
        if (n == "x\\0") {
            n = std::string("x\0y", 3);
        }
        string name(n);
        for (auto e : {f.stat(name).error(), f.read_dir(name).error(), f.read_file(name).error(), f.open(name).error(),
                       f.write_file(name, "x").error(), f.mkdir(name).error(), f.remove(name).error(), f.rename(name, "ok").error(),
                       f.rename("ok", name).error()}) {
            EXPECT_EQ(e.code(), io::errc::invalid_path) << n;
        }
    }
    // the root takes no write, no removal, no rename
    EXPECT_EQ(f.write_file(".", "x").error().code(), io::errc::invalid_path);
    EXPECT_EQ(f.remove(".").error().code(), io::errc::invalid_path);
    EXPECT_EQ(f.mkdir(".").error().code(), io::errc::invalid_path);
    EXPECT_TRUE(f.mkdir_all("."));
    EXPECT_EQ(io::detail::valid_fs_name("a/b.c"), true);
    EXPECT_EQ(io::detail::valid_fs_name("..a/b..") , true);   // dots inside a name are a name
}

TEST(IoVirtualFs_Tests, AnEmptyHandle) {
    io::fs f;
    EXPECT_FALSE(f);
    EXPECT_THROW((void)f.stat("."), std::logic_error);   // an empty value (DESIGN 781)
    EXPECT_THROW((void)f.write_file("a", "x"), std::logic_error);
    io::fs m = io::memory_fs();
    EXPECT_TRUE(m);
}

TEST(IoVirtualFs_Tests, Memory) {
    io::fs f = io::memory_fs();
    writable(f);
    // copies share the tree
    io::fs copy = f;
    ASSERT_TRUE(copy.write_file("shared", "s"));
    EXPECT_EQ(text(f, "shared"), "s");
    // a read keeps the bytes it read, whatever is written after
    ASSERT_TRUE(f.write_file("v", "one"));
    auto kept = f.read_file("v").value();
    auto reader = f.open("v").value();
    ASSERT_TRUE(f.write_file("v", "two"));
    EXPECT_EQ(std::string(reinterpret_cast<const char*>(kept.data()), kept.size()), "one");
    EXPECT_EQ(io::read_all_text(reader).value(), "one");
    // a directory into itself
    ASSERT_TRUE(f.mkdir_all("p/q"));
    EXPECT_EQ(f.rename("p", "p/q/r").error().code(), std::errc::invalid_argument);
    // a file over a directory and the other way
    EXPECT_EQ(f.write_file("p", "x").error().code(), std::errc::is_a_directory);
    EXPECT_EQ(f.read_file("p").error().code(), std::errc::is_a_directory);
}

namespace {
    // A chain "d/d/.../d" of n directories
    string chain(size_t n) {
        std::string p;
        p.reserve(2 * n);
        for (size_t i = 0; i < n; ++i) {
            p += i ? "/d" : "d";
        }
        return string(p);
    }

    // What a deep name costs memory_fs: made with its parents, a file
    // written at its bottom, read back, listed, stat-ed
    bool deep(const string& path) {
        io::fs f = io::memory_fs();
        if (!f.mkdir_all(path)) {
            return false;
        }
        const string file = path + "/leaf";
        return f.write_file(file, "x") && f.read_text(file).value_or(string()) == "x" && f.read_dir(path).value().size() == 1
               && f.stat(path).value().is_directory();
    }
}

// fuzz-caps (the fs_names harness, its seed large-deep-wide timed out at
// 2.5 GB): memory_fs kept one map of whole paths, so a chain of depth d,
// named by 2d bytes, held d keys of up to 2d bytes (d^2 bytes; 1.6 GB for
// 40 000 levels) and mkdir_all made every prefix as a string; a lookup
// compared whole paths. Now a directory holds its entries by their names
// and a name is walked a component after another: the time of a chain of
// 4n levels is about 4 times that of n (16 times before). A name is at
// most FsMaxResolved bytes (review c1-g1 R2): 127 and 508 levels
TEST(IoVirtualFs_Tests, MemoryDeepNamesInLinearTime) {
    EXPECT_LINEAR(chain, deep, linearity::Options{.n = 127, .max_n = 508});
}

// The memory of a chain a level: its node (the entries' map of one name,
// the name "d" and the node's own fields) and the garbage of the walk (none
// a level but the component's string). Bound 512 bytes a level (2 bytes of
// the name): the old map of whole paths took a key of the path's length a
// level, a quarter of the chain's length on average (500 bytes at 1000
// levels, 2000 at 4000), and mkdir_all a string of each prefix besides.
// 127 and 508 levels: a name is at most FsMaxResolved bytes (review c1-g1
// R2). Managed memory is counted in Debug only: skipped in Release
TEST(IoVirtualFs_Tests, MemoryDeepNamesMemoryLinear) {
    EXPECT_MEMORY_LINEAR(chain, deep, memory_linearity::Options{.n = 127, .peak_per_unit = 512, .allocated_per_unit = 512});
}

// The tree's operations at depth: a deep directory renamed whole (one
// entry moved, what is under it with it), removed only when empty
TEST(IoVirtualFs_Tests, MemoryDeepRenameAndRemove) {
    io::fs f = io::memory_fs();
    const string deep_name = chain(500);
    ASSERT_TRUE(f.mkdir_all(deep_name));
    ASSERT_TRUE(f.write_file(deep_name + "/leaf", "x"));
    ASSERT_TRUE(f.rename("d/d", "e"));
    EXPECT_FALSE(f.exists("d/d"));
    EXPECT_TRUE(f.stat("d").value().is_directory());
    const string moved = string("e") + string(deep_name.as_string_view().substr(3));
    EXPECT_EQ(text(f, (moved + "/leaf").str().c_str()), "x");
    EXPECT_EQ(f.remove(moved).error().code(), std::errc::directory_not_empty);
    ASSERT_TRUE(f.remove(moved + "/leaf"));
    ASSERT_TRUE(f.remove(moved));
    EXPECT_EQ(names(f.read_dir(string(moved.as_string_view().substr(0, moved.size() - 2)))), "");
    // a name through a file is no name
    ASSERT_TRUE(f.write_file("file", "y"));
    EXPECT_TRUE(f.stat("file/under").error().is_not_found());
    EXPECT_EQ(f.mkdir_all("file/under").error().code(), std::errc::not_a_directory);
    EXPECT_EQ(f.mkdir_all("file/under").error().path(), "file");
    EXPECT_EQ(f.write_file("file/under", "z").error().code(), std::errc::not_a_directory);
}

TEST(IoVirtualFs_Tests, MemoryFromThreads) {
    io::fs f = io::memory_fs();
    sgcl::box<io::fs> shared(f);
    std::vector<std::thread> threads;
    for (int t = 0; t < 4; ++t) {
        threads.emplace_back([&shared, t] {
            for (int i = 0; i < 200; ++i) {
                string name("t" + std::to_string(t) + "_" + std::to_string(i));
                (void)shared->write_file(name, "x");
                (void)shared->read_dir(".");
                (void)shared->remove(name);
            }
        });
    }
    for (auto& th : threads) {
        th.join();
    }
    EXPECT_EQ(names(f.read_dir(".")), "");
}

struct IoDirFs_Tests : testing::Test {
    std::string _dir;

    void SetUp() override {
        _dir = io::make_temp_dir(sgcl_test::temp_root_str(), "sgcl-dirfs-*").value().str();
    }

    void TearDown() override {
        io::remove_all(string(_dir));
    }

    string at(const char* name) const {
        return io::path::join(string(_dir), name);
    }
};

TEST_F(IoDirFs_Tests, TheDisk) {
    ASSERT_TRUE(io::mkdir(at("root")));
    auto f = io::dir_fs(at("root"));
    ASSERT_TRUE(f) << f.error().message();
    writable(*f);
    // what it writes is on the disk
    ASSERT_TRUE(f->write_file("on-disk", "here"));
    EXPECT_EQ(io::read_text(at("root/on-disk")).value(), "here");
}

TEST_F(IoDirFs_Tests, ConfinedToItsRoot) {
    ASSERT_TRUE(io::mkdir_all(at("root/inner")));
    ASSERT_TRUE(io::write_file(at("secret"), "outside"));
    ASSERT_TRUE(io::write_file(at("root/inner/ok"), "inside"));
    ASSERT_TRUE(io::symlink("../secret", at("root/out-file")));
    ASSERT_TRUE(io::symlink("..", at("root/out-dir")));
    ASSERT_TRUE(io::symlink(at("secret"), at("root/out-absolute")));
    ASSERT_TRUE(io::symlink("inner/ok", at("root/in-link")));
    ASSERT_TRUE(io::symlink("inner", at("root/in-dir")));
    io::fs f = io::dir_fs(at("root")).value();
    for (const char* escape : {"out-file", "out-dir/secret", "out-absolute", "out-dir"}) {
        auto r = f.read_file(escape);
        ASSERT_FALSE(r) << escape;
        EXPECT_EQ(r.error().code(), io::errc::insecure_path) << escape;
    }
    EXPECT_EQ(f.write_file("out-dir/new", "x").error().code(), io::errc::insecure_path);
    EXPECT_FALSE(io::exists(at("new")));
    EXPECT_EQ(f.read_dir("out-dir").error().code(), io::errc::insecure_path);
    // a link inside is followed
    EXPECT_EQ(text(f, "in-link"), "inside");
    EXPECT_EQ(text(f, "in-dir/ok"), "inside");
    // open as read_file: the escapes refused, the links inside followed
    for (const char* escape : {"out-file", "out-dir/secret", "out-absolute"}) {
        auto r = f.open(escape);
        ASSERT_FALSE(r) << escape;
        EXPECT_EQ(r.error().code(), io::errc::insecure_path) << escape;
    }
    EXPECT_EQ(io::read_all(f.open("in-dir/ok").value()).value().size(), 6u);
    EXPECT_EQ(io::read_all(f.open("inner/ok").value()).value().size(), 6u);
    // what is not there, and a directory, named by the name in the tree
    auto missing = f.read_file("inner/none");
    ASSERT_FALSE(missing);
    EXPECT_TRUE(missing.error().is_not_found());
    EXPECT_EQ(missing.error().op(), "read_file");
    EXPECT_EQ(missing.error().path(), "inner/none");
    auto missing_open = f.open("none");
    ASSERT_FALSE(missing_open);
    EXPECT_TRUE(missing_open.error().is_not_found());
    EXPECT_EQ(missing_open.error().op(), "open");
    auto dir = f.read_file("inner");
    ASSERT_FALSE(dir);
    EXPECT_EQ(dir.error().code(), std::errc::is_a_directory);
    EXPECT_EQ(dir.error().path(), "inner");
    // a link removed is the link, not what it points to
    ASSERT_TRUE(f.remove("out-file"));
    EXPECT_TRUE(io::exists(at("secret")));
}

TEST_F(IoDirFs_Tests, ARootThatIsNone) {
    auto missing = io::dir_fs(at("missing"));
    ASSERT_FALSE(missing);
    EXPECT_TRUE(missing.error().is_not_found());
    EXPECT_EQ(missing.error().op(), "dir_fs");
    ASSERT_TRUE(io::write_file(at("file"), "x"));
    auto file = io::dir_fs(at("file"));
    ASSERT_FALSE(file);
    EXPECT_EQ(file.error().code(), std::errc::not_a_directory);
    // a root by a link: the link's target is the root
    ASSERT_TRUE(io::mkdir(at("real")));
    ASSERT_TRUE(io::write_file(at("real/f"), "via link"));
    ASSERT_TRUE(io::symlink("real", at("alias")));
    EXPECT_EQ(text(io::dir_fs(at("alias")).value(), "f"), "via link");
}

TEST(IoVirtualFs_Tests, Sub) {
    io::fs f = io::memory_fs();
    ASSERT_TRUE(f.mkdir_all("site/css"));
    ASSERT_TRUE(f.write_file("site/index.html", "<h1>"));
    ASSERT_TRUE(f.write_file("site/css/a.css", "a{}"));
    ASSERT_TRUE(f.write_file("other", "not in the sub"));
    io::fs site = f.sub("site");
    EXPECT_EQ(names(site.read_dir(".")), "css/ index.html");
    EXPECT_EQ(paths(site.read_dir("css")), "css/a.css");
    EXPECT_EQ(text(site, "index.html"), "<h1>");
    EXPECT_EQ(site.stat(".").value().name, ".");
    EXPECT_TRUE(site.read_file("other").error().is_not_found());
    EXPECT_EQ(site.read_file("missing").error().path(), "missing");   // the sub's name, not the base's
    ASSERT_TRUE(site.write_file("new", "n"));
    EXPECT_EQ(text(f, "site/new"), "n");
    ASSERT_TRUE(site.mkdir("w"));
    writable(site.sub("w"));
    // a sub of a sub, of the root, of a name that is none
    EXPECT_EQ(text(f.sub("site").sub("css"), "a.css"), "a{}");
    EXPECT_EQ(text(f.sub("."), "other"), "not in the sub");
    EXPECT_EQ(f.sub("../x").stat(".").error().code(), io::errc::invalid_path);   // as f.stat("../x") fails
    EXPECT_TRUE(f.sub("nowhere").read_dir(".").error().is_not_found());
}

TEST(IoVirtualFs_Tests, Overlay) {
    io::fs lower = io::memory_fs();
    io::fs upper = io::memory_fs();
    ASSERT_TRUE(lower.mkdir_all("conf/d"));
    ASSERT_TRUE(lower.write_file("conf/a", "lower a"));
    ASSERT_TRUE(lower.write_file("conf/b", "lower b"));
    ASSERT_TRUE(lower.write_file("conf/d/x", "lower x"));
    ASSERT_TRUE(upper.mkdir("conf"));
    ASSERT_TRUE(upper.write_file("conf/b", "upper b"));
    ASSERT_TRUE(upper.write_file("conf/c", "upper c"));
    io::fs both = io::overlay(upper, lower);
    EXPECT_EQ(text(both, "conf/a"), "lower a");
    EXPECT_EQ(text(both, "conf/b"), "upper b");
    EXPECT_EQ(text(both, "conf/c"), "upper c");
    EXPECT_EQ(names(both.read_dir("conf")), "a b c d/");
    EXPECT_EQ(names(both.read_dir("conf/d")), "x");
    EXPECT_EQ(io::read_all_text(both.open("conf/a").value()).value(), "lower a");
    // writes go up, the directories of the lower one made there
    ASSERT_TRUE(both.write_file("conf/d/y", "new y"));
    EXPECT_EQ(text(upper, "conf/d/y"), "new y");
    EXPECT_FALSE(lower.exists("conf/d/y"));
    EXPECT_EQ(names(both.read_dir("conf/d")), "x y");
    ASSERT_TRUE(both.write_file("conf/a", "changed a"));
    EXPECT_EQ(text(both, "conf/a"), "changed a");
    EXPECT_EQ(text(lower, "conf/a"), "lower a");
    // the lower one is never written
    ASSERT_TRUE(upper.remove("conf/a"));
    EXPECT_EQ(both.remove("conf/a").error().code(), std::errc::read_only_file_system);
    EXPECT_EQ(both.rename("conf/d/x", "conf/z").error().code(), std::errc::read_only_file_system);
    EXPECT_TRUE(both.mkdir("conf/d").error().is_exists());
    ASSERT_TRUE(both.remove("conf/c"));
    EXPECT_FALSE(both.exists("conf/c"));
    EXPECT_TRUE(both.read_file("missing").error().is_not_found());
}

namespace {
    const io::embedded_file Embedded[] = {
        {"index.html", reinterpret_cast<const unsigned char*>("<h1>embedded</h1>"), 17},
        {"css/site.css", reinterpret_cast<const unsigned char*>("body{}"), 6},
        {"css/deep/x.css", reinterpret_cast<const unsigned char*>(""), 0},
        {"../escape", reinterpret_cast<const unsigned char*>("no"), 2},   // no valid name: left out
        {"", reinterpret_cast<const unsigned char*>("no"), 2},
    };
}

TEST(IoVirtualFs_Tests, Embedded) {
    io::fs f = io::embedded_fs(Embedded);
    EXPECT_EQ(names(f.read_dir(".")), "css/ index.html");
    EXPECT_EQ(names(f.read_dir("css")), "deep/ site.css");
    EXPECT_EQ(paths(f.read_dir("css/deep")), "css/deep/x.css");
    EXPECT_EQ(text(f, "index.html"), "<h1>embedded</h1>");
    EXPECT_EQ(text(f, "css/deep/x.css"), "");
    EXPECT_EQ(f.stat("css/site.css").value().size, 6u);
    EXPECT_TRUE(f.stat("css").value().is_directory());
    EXPECT_EQ(io::read_all_text(f.open("index.html").value()).value(), "<h1>embedded</h1>");
    EXPECT_TRUE(f.read_file("escape").error().is_not_found());
    EXPECT_EQ(f.read_file("css").error().code(), std::errc::is_a_directory);
    EXPECT_EQ(f.read_dir("index.html").error().code(), std::errc::not_a_directory);
    // read-only
    EXPECT_EQ(f.write_file("new", "x").error().code(), std::errc::read_only_file_system);
    EXPECT_EQ(f.mkdir("d").error().code(), std::errc::read_only_file_system);
    EXPECT_EQ(f.remove("index.html").error().code(), std::errc::read_only_file_system);
    EXPECT_EQ(f.rename("index.html", "x").error().code(), std::errc::read_only_file_system);
    // an overlay of the disk's over the embedded: the program's assets with local changes
    io::fs local = io::memory_fs();
    ASSERT_TRUE(local.write_file("index.html", "<h1>local</h1>"));
    io::fs site = io::overlay(local, f);
    EXPECT_EQ(text(site, "index.html"), "<h1>local</h1>");
    EXPECT_EQ(text(site, "css/site.css"), "body{}");
    EXPECT_EQ(io::embedded_fs(Embedded, 0).read_dir(".").value().size(), 0u);
}

namespace {
    // A file system of the program's own: one file, read-only, by the
    // three methods io::family::file_system asks, which it declares
    struct OneFile {
        using families = sgcl::families<io::family::file_system>;

        io::file_info info(std::string_view name) const {
            io::file_info i;
            i.name = string(name);
            i.type = name == "." ? io::file_type::directory : io::file_type::regular;
            i.size = name == "." ? 0 : 5;
            return i;
        }

        sgcl::expected<io::file_info, io::error> stat(std::string_view name) const {
            if (name != "." && name != "hello") {
                return sgcl::unexpected(io::error(std::make_error_code(std::errc::no_such_file_or_directory), "stat", string(name)));
            }
            return info(name);
        }

        sgcl::expected<vector<io::directory_entry>, io::error> read_dir(std::string_view name) const {
            if (name != ".") {
                return sgcl::unexpected(io::error(std::make_error_code(std::errc::not_a_directory), "read_dir", string(name)));
            }
            return vector<io::directory_entry>{io::directory_entry{string("hello"), string("hello"), io::file_type::regular}};
        }

        sgcl::expected<vector<sgcl::byte>, io::error> read_file(std::string_view name) const {
            if (name != "hello") {
                return sgcl::unexpected(io::error(std::make_error_code(std::errc::no_such_file_or_directory), "read_file", string(name)));
            }
            string t("world");
            return vector<sgcl::byte>(reinterpret_cast<const sgcl::byte*>(t.data()), reinterpret_cast<const sgcl::byte*>(t.data()) + t.size());
        }
    };

    static_assert(sgcl::req::declares<OneFile, io::family::file_system>);
    static_assert(!sgcl::req::declares<int, io::family::file_system>);

    // An lvalue of a plain object does not bind (DESIGN 734 point 5): a
    // tracked_ptr or a temporary does
    static_assert(!std::is_constructible_v<io::fs, OneFile&>);
    static_assert(!std::is_constructible_v<io::fs, const OneFile&>);
    static_assert(std::is_constructible_v<io::fs, OneFile&&>);
    static_assert(std::is_constructible_v<io::fs, tracked_ptr<OneFile>>);
}

TEST(IoVirtualFs_Tests, OfTheProgramsOwn) {
    io::fs f = OneFile{};
    EXPECT_EQ(text(f, "hello"), "world");
    EXPECT_EQ(names(f.read_dir(".")), "hello");
    EXPECT_EQ(io::read_all_text(f.open("hello").value()).value(), "world");   // open made of read_file
    EXPECT_EQ(f.write_file("x", "y").error().code(), std::errc::read_only_file_system);
    EXPECT_EQ(f.read_file("../etc/passwd").error().code(), io::errc::invalid_path);   // never reaches it
    tracked_ptr<OneFile> own = make_tracked<OneFile>();
    io::fs held = own;   // held by the value, the program's object the collector's
    EXPECT_TRUE(held.exists("hello"));
    EXPECT_TRUE(held == io::fs(own));
    EXPECT_FALSE(held == f);
}

TEST(IoVirtualFs_Tests, FromATask) {
    auto t = []() -> async::task<std::string> {
        io::fs f = io::memory_fs();
        (void)f.write_file("t", "in a task");
        co_return std::string(f.read_text("t").value().as_string_view());
    };
    EXPECT_EQ(async::spawn(t()).wait(), "in a task");
}

#endif
