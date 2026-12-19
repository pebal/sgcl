//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The walks of io whose depth comes from outside, without recursion (DESIGN
// 545, 546, 549; batch B1): walk_dir, copy_dir (its walk, and on macOS the
// scan of the tree before a clone), the directories a recursive watch adds
// (detail::watch_tree, inotify's), io::glob (a step a component of the
// pattern, `**` over a tree), glob_pattern::match (a level a `**`) and
// path::glob (a level an element of the pattern). Each runs on a thread of
// 128 KB of stack (small_stack, eight times that under a sanitizer), over
// the deepest tree the platform lets a walk by paths go (a path shorter than
// PATH_MAX: some 480 levels under macOS's temporary directory, some 2000 on
// Linux; the tree is made through descriptors, so it may go deeper, and one
// does, to see the error there) or over a pattern of 10 000 components; the
// recursions they replace overflowed the stack there. The results, their
// order and the errors are those the recursions gave, but at the limit: a
// directory whose path is past PATH_MAX, which the walks cannot enter, is
// an error ENAMETOOLONG each reports as it reports its others (DESIGN 550),
// where walk_dir showed an entry of no type and went past it, the scan of
// copy_dir said ENOTSUP, globs and maildir's removal said nothing.
#if !defined(_WIN32)

#include <tests/common/deep_tree.h>
#include <src/io/watch.h>   // detail::watch_tree (DESIGN 997 D1: out of the public header)
#include <tests/common/small_stack.h>
#include <tests/types.h>
#include <tests/common/temp_dir.h>

#include <algorithm>
#include <cerrno>
#include <cstdint>
#include <cstdlib>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <sys/stat.h>
#include <sys/resource.h>
#include <fcntl.h>
#include <unistd.h>

namespace {
    namespace io = sgcl::io;
    using sgcl::string;
    using small_stack::on_stack;

    constexpr size_t Stack = 128 * 1024;

    std::string repeat(const std::string& s, size_t n) {
        std::string out;
        out.reserve(s.size() * n);
        for (size_t i = 0; i < n; ++i) {
            out += s;
        }
        return out;
    }

    std::vector<std::string> texts(const sgcl::vector<string>& v) {
        std::vector<std::string> out;
        for (const auto& s : v) {
            out.push_back(std::string(s.as_string_view()));
        }
        return out;
    }

    struct IoDeepWalks_Tests : testing::Test {
        std::string _dir;
        std::vector<std::pair<std::string, size_t>> _chains;   // removed level by level at the end

        void SetUp() override {
            _dir = io::make_temp_dir(sgcl_test::temp_root_str(), "sgcl-deep-*").value().str();
        }

        void TearDown() override {
            for (const auto& [root, levels] : _chains) {
                EXPECT_TRUE(deep_tree::remove_chain(root, levels, "d")) << root;
            }
            io::remove_all(string(_dir));
        }

        // A directory of the test's own, made
        std::string sub(const std::string& name) {
            const std::string p = _dir + "/" + name;
            EXPECT_EQ(::mkdir(p.c_str(), 0755), 0) << p;
            return p;
        }

        // root/d/d/.../d, `levels` of them, and a file "leaf" in the deepest
        void chain(const std::string& root, size_t levels, bool leaf = true) {
            ASSERT_TRUE(deep_tree::make_chain(root, levels, "d", leaf ? "leaf" : ""));
            _chains.push_back({root, levels});
        }

        // A tree a copy made, removed level by level at the end: registered
        // after the copy, and only when the copy made its root
        void removed_later(const std::string& root, size_t levels) {
            if (::access(root.c_str(), F_OK) == 0) {
                _chains.push_back({root, levels});
            }
        }
    };

    // Each directory of the chain under root and then its leaf, as a walk
    // from the root writes them
    std::vector<std::string> chain_walk(const std::string& root, size_t levels) {
        std::vector<std::string> out;
        std::string p = root;
        for (size_t i = 0; i < levels; ++i) {
            p += "/d";
            out.push_back(p);
        }
        out.push_back(p + "/leaf");
        return out;
    }

    // The paths walk_dir gives under root, the errors with theirs ("!" before)
    std::vector<std::string> walk_of(const std::string& root, io::walk_action (*decide)(const std::string&) = nullptr) {
        std::vector<std::string> seen;
        auto r = io::walk_dir(string(root), [&](const io::directory_entry& e, const sgcl::optional<io::error>& err) {
            const std::string path(e.path.as_string_view());
            seen.push_back(err ? "!" + path + " " + std::to_string(err->code().value()) : path);
            return decide ? decide(path) : io::walk_action::next;
        });
        EXPECT_TRUE(r);
        return seen;
    }
}

// ---------------------------------------------------------------- walk_dir

TEST_F(IoDeepWalks_Tests, WalkDirOverTheDeepestTreeOnASmallStack) {
    const std::string root = sub("s");
    const size_t levels = deep_tree::deepest(root, "d", "leaf");
    ASSERT_GT(levels, 400u);
    chain(root, levels);
    std::vector<std::string> seen;
    on_stack([&] { seen = walk_of(root); }, Stack);
    EXPECT_EQ(seen, chain_walk(root, levels));
}

// Past what a path can name: the directory whose path is too long is an
// entry of its parent's listing, a directory (typed through the parent's
// descriptor, its own path refused), then its listing fails: reported once
// more with the error ENAMETOOLONG, as a directory that cannot be read, and
// the walk goes on to its end (DESIGN 550; it was an entry of no type,
// passed over). The task's walk the same
TEST_F(IoDeepWalks_Tests, WalkDirPastWhatAPathNames) {
    const std::string root = sub("s");
    const size_t levels = deep_tree::deepest(root, "d");
    chain(root, levels + 3, false);
    auto record = [](std::vector<std::string>& seen) {
        return [&seen](const io::directory_entry& e, const sgcl::optional<io::error>& err) {
            seen.push_back(std::string(e.path.as_string_view())
                           + (err ? " error " + std::to_string(err->code().value())
                              : e.type == io::file_type::directory ? " directory" : e.type == io::file_type::unknown ? " unknown" : " other"));
            return io::walk_action::next;
        };
    };
    std::vector<std::string> seen, by_task;
    on_stack([&] { EXPECT_TRUE(io::walk_dir(string(root), record(seen))); }, Stack);
    EXPECT_TRUE(sgcl::async::spawn(io::async_walk_dir(string(root), record(by_task))).wait());
    std::vector<std::string> expected;
    std::string p = root;
    for (size_t i = 0; i < levels + 1; ++i) {
        p += "/d";
        expected.push_back(p + " directory");
    }
    expected.push_back(p + " error " + std::to_string(ENAMETOOLONG));
    EXPECT_EQ(seen, expected);
    EXPECT_EQ(by_task, expected);
}

// skip_dir and stop deep in the tree: nothing below the skipped directory,
// nothing after the stop
TEST_F(IoDeepWalks_Tests, WalkDirSkipsAndStopsDeep) {
    const std::string root = sub("s");
    const size_t levels = deep_tree::deepest(root, "d", "leaf");
    ASSERT_GT(levels, 300u);
    chain(root, levels);
    static std::string skip_at, stop_at;
    skip_at = deep_tree::chain_path(root, 300, "d");
    stop_at = deep_tree::chain_path(root, 200, "d");
    std::vector<std::string> skipped, stopped;
    on_stack([&] {
        skipped = walk_of(root, [](const std::string& p) { return p == skip_at ? io::walk_action::skip_dir : io::walk_action::next; });
        stopped = walk_of(root, [](const std::string& p) { return p == stop_at ? io::walk_action::stop : io::walk_action::next; });
    }, Stack);
    auto all = chain_walk(root, levels);
    EXPECT_EQ(skipped, std::vector<std::string>(all.begin(), all.begin() + 300));
    EXPECT_EQ(stopped, std::vector<std::string>(all.begin(), all.begin() + 200));
}

// The order of a tree that branches: the walk's against the task's (which
// was a loop over a stack of listings already), and against the order
// written out by hand: sorted by name in each directory, a directory before
// its contents
TEST_F(IoDeepWalks_Tests, WalkDirOrderOfABranchingTree) {
    const std::string root = sub("t");
    for (const char* d : {"b", "b/y", "b/x", "b/x/k", "a", "c"}) {
        ASSERT_EQ(::mkdir((root + "/" + d).c_str(), 0755), 0);
    }
    for (const char* f : {"b/x/k/f", "b/z", "a/f", "e"}) {
        ASSERT_TRUE(io::write_file(string(root + "/" + f), "x"));
    }
    std::vector<std::string> seen;
    on_stack([&] { seen = walk_of(root); }, Stack);
    std::vector<std::string> expected;
    for (const char* p : {"a", "a/f", "b", "b/x", "b/x/k", "b/x/k/f", "b/y", "b/z", "c", "e"}) {
        expected.push_back(root + "/" + p);
    }
    EXPECT_EQ(seen, expected);
    std::vector<std::string> by_task;
    auto r = sgcl::async::spawn(io::async_walk_dir(string(root), [&](const io::directory_entry& e, const sgcl::optional<io::error>&) {
        by_task.push_back(std::string(e.path.as_string_view()));
        return io::walk_action::next;
    })).wait();
    EXPECT_TRUE(r);
    EXPECT_EQ(by_task, expected);
}

// A directory that cannot be read, two levels down, with entries after it
// in its parent and after its parent: the walk reports it once more with
// EACCES and goes on to the end, the task's walk alike (a process that may
// read anything, root, reads it: skipped then)
TEST_F(IoDeepWalks_Tests, WalkDirGoesOnPastAnUnreadableDirectory) {
    if (::geteuid() == 0) {
        GTEST_SKIP() << "root reads a directory of mode 0";
    }
    const std::string root = sub("t");
    for (const char* d : {"a", "a/b", "a/c", "d"}) {
        ASSERT_EQ(::mkdir((root + "/" + d).c_str(), 0755), 0);
    }
    for (const char* f : {"a/b/hidden", "a/c/f", "d/g"}) {
        ASSERT_TRUE(io::write_file(string(root + "/" + f), "x"));
    }
    ASSERT_EQ(::chmod((root + "/a/b").c_str(), 0), 0);
    std::vector<std::string> seen, by_task;
    on_stack([&] { seen = walk_of(root); }, Stack);
    auto r = sgcl::async::spawn(io::async_walk_dir(string(root), [&](const io::directory_entry& e, const sgcl::optional<io::error>& err) {
        const std::string path(e.path.as_string_view());
        by_task.push_back(err ? "!" + path + " " + std::to_string(err->code().value()) : path);
        return io::walk_action::next;
    })).wait();
    ASSERT_EQ(::chmod((root + "/a/b").c_str(), 0755), 0);
    EXPECT_TRUE(r);
    std::vector<std::string> expected;
    for (const char* p : {"a", "a/b", "!a/b", "a/c", "a/c/f", "d", "d/g"}) {
        expected.push_back(p[0] == '!' ? "!" + root + "/" + (p + 1) + " " + std::to_string(EACCES) : root + "/" + p);
    }
    EXPECT_EQ(seen, expected);
    EXPECT_EQ(by_task, expected);
}

// ---------------------------------------------------------------- copy_dir

// To a path that is free (macOS: the scan of the tree, then a clone; Linux:
// the walk), into a directory that exists (the walk), with links followed
// (the walk): each copy as deep as its source, the leaf's bytes and the
// deepest directory's mode with it
TEST_F(IoDeepWalks_Tests, CopyDirOfTheDeepestTreeOnASmallStack) {
    const std::string source = sub("s");
    const size_t levels = deep_tree::deepest(source, "d", "leaf");
    chain(source, levels);
    const std::string deepest = deep_tree::chain_path(source, levels, "d");
    ASSERT_EQ(::chmod(deepest.c_str(), 0750), 0);
    const std::string free = _dir + "/c", existing = sub("w"), followed = _dir + "/f";   // as long as the source's
    on_stack([&] {
        auto a = io::copy_dir(string(source), string(free));
        EXPECT_TRUE(a) << (a ? "" : std::string(a.error().message().as_string_view()));
        auto b = io::copy_dir(string(source), string(existing));
        EXPECT_TRUE(b) << (b ? "" : std::string(b.error().message().as_string_view()));
        auto c = io::copy_dir(string(source), string(followed), {.follow_links = true});
        EXPECT_TRUE(c) << (c ? "" : std::string(c.error().message().as_string_view()));
    }, Stack);
    removed_later(free, levels);
    removed_later(existing, levels);
    removed_later(followed, levels);
    for (const std::string& copy : {free, existing, followed}) {
        EXPECT_EQ(walk_of(copy), chain_walk(copy, levels)) << copy;
        auto leaf = io::read_text(string(deep_tree::chain_path(copy, levels, "d") + "/leaf"));
        ASSERT_TRUE(leaf) << copy;
        EXPECT_EQ(std::string(leaf->as_string_view()), "leaf");
        struct ::stat st;
        ASSERT_EQ(::stat(deep_tree::chain_path(copy, levels, "d").c_str(), &st), 0);
        EXPECT_EQ(st.st_mode & 07777, 0750u) << copy;
    }
}

// A link at the bottom of the tree back to its root, followed: the root is
// met again below itself, ELOOP naming the link, what was copied before
// it stays
TEST_F(IoDeepWalks_Tests, CopyDirMeetsItsRootAgainAtTheBottom) {
    const std::string source = sub("s");
    const size_t levels = deep_tree::deepest(source, "d", "up");
    chain(source, levels, false);
    const std::string link = deep_tree::chain_path(source, levels, "d") + "/up";
    ASSERT_EQ(::symlink(source.c_str(), link.c_str()), 0);
    const std::string to = _dir + "/c";
    on_stack([&] {
        auto r = io::copy_dir(string(source), string(to), {.follow_links = true});
        ASSERT_FALSE(r);
        EXPECT_EQ(r.error().code(), std::errc::too_many_symbolic_link_levels);
        EXPECT_EQ(std::string(r.error().path().as_string_view()), link);
    }, Stack);
    removed_later(to, levels);
    struct ::stat st;
    EXPECT_EQ(::stat(deep_tree::chain_path(to, levels, "d").c_str(), &st), 0);   // the directories made before it
}

// The same tree copied: the unreadable directory is the first error and
// stops the copy (EACCES of its listing, naming it); into a directory that
// exists, what came before it stays (a/ and a/b/, made writable for its
// contents, nothing in it), nothing after it is copied (a/c, d); to a path
// that is free on macOS, the scan before the clone stops at it and nothing
// is made
TEST_F(IoDeepWalks_Tests, CopyDirStopsAtAnUnreadableDirectory) {
    if (::geteuid() == 0) {
        GTEST_SKIP() << "root reads a directory of mode 0";
    }
    const std::string root = sub("t");
    for (const char* d : {"a", "a/b", "a/c", "d"}) {
        ASSERT_EQ(::mkdir((root + "/" + d).c_str(), 0755), 0);
    }
    for (const char* f : {"a/b/hidden", "a/c/f", "d/g"}) {
        ASSERT_TRUE(io::write_file(string(root + "/" + f), "x"));
    }
    ASSERT_EQ(::chmod((root + "/a/b").c_str(), 0), 0);
    const std::string existing = sub("w"), free = _dir + "/c";
    std::vector<std::pair<int, std::string>> errors;   // plain data: the thread's handles stay on its stack
    on_stack([&] {
        auto a = io::copy_dir(string(root), string(existing));
        auto b = io::copy_dir(string(root), string(free));
        for (auto* r : {&a, &b}) {
            errors.push_back(*r ? std::pair<int, std::string>{0, ""} : std::pair<int, std::string>{r->error().code().value(), std::string(r->error().path().as_string_view())});
        }
    }, Stack);
    ASSERT_EQ(::chmod((root + "/a/b").c_str(), 0755), 0);
    ASSERT_EQ(errors.size(), 2u);
    for (const auto& [code, path] : errors) {
        EXPECT_EQ(code, EACCES);
        EXPECT_EQ(path, root + "/a/b");
    }
    EXPECT_EQ(walk_of(existing), (std::vector<std::string>{existing + "/a", existing + "/a/b"}));
#if defined(__APPLE__)
    EXPECT_FALSE(io::exists(string(free)));
#else
    EXPECT_EQ(walk_of(free), (std::vector<std::string>{free + "/a", free + "/a/b"}));   // no clone: the walk
#endif
}

// Past what a path can name, each way copy_dir copies: the first directory
// whose path is too long stops the copy with ENAMETOOLONG naming it (the
// scan before a clone said ENOTSUP there; DESIGN 550)
TEST_F(IoDeepWalks_Tests, CopyDirPastWhatAPathNames) {
    const std::string source = sub("s");
    const size_t levels = deep_tree::deepest(source, "d");
    chain(source, levels + 2);
    const std::string free = _dir + "/c", existing = sub("w"), followed = _dir + "/f";
    const std::string refused = deep_tree::chain_path(source, levels + 1, "d");
    on_stack([&] {
        auto a = io::copy_dir(string(source), string(free));
        auto b = io::copy_dir(string(source), string(existing));
        auto c = io::copy_dir(string(source), string(followed), {.follow_links = true});
        for (auto* r : {&a, &b, &c}) {
            ASSERT_FALSE(*r);
            EXPECT_EQ(r->error().code(), std::errc::filename_too_long);
            EXPECT_EQ(std::string(r->error().path().as_string_view()), refused);
        }
    }, Stack);
#if defined(__APPLE__)
    EXPECT_FALSE(io::exists(string(free)));   // the scan refused it before the clone made anything
#endif
    removed_later(free, levels + 2);
    removed_later(existing, levels + 2);
    removed_later(followed, levels + 2);
}

// ---------------------------------------------------------------- the directories a recursive watch adds

// The order inotify's watches are added in: the root, then each
// directory's subdirectories in the order of its listing, each before
// those under it; one not watched is not entered
TEST_F(IoDeepWalks_Tests, WatchTreeOrder) {
    const std::string root = sub("t");
    for (const char* d : {"b", "b/y", "b/x", "b/x/k", "a", "a/q", "c"}) {
        ASSERT_EQ(::mkdir((root + "/" + d).c_str(), 0755), 0);
    }
    ASSERT_TRUE(io::write_file(string(root + "/b/f"), "x"));
    std::vector<std::string> added;
    EXPECT_EQ(io::detail::watch_tree(root, [&](const std::string& d) {
        added.push_back(d);
        return d != root + "/a" ? 0 : EACCES;   // not watched: not entered
    }), "");
    std::vector<std::string> expected;
    expected.push_back(root);
    for (const char* p : {"a", "b", "b/x", "b/x/k", "b/y", "c"}) {
        expected.push_back(root + "/" + p);
    }
    EXPECT_EQ(added, expected);
    added.clear();
    io::detail::watch_tree(root, [&](const std::string& d) {
        added.push_back(d);
        return EACCES;
    });
    EXPECT_EQ(added, std::vector<std::string>{root});
}

TEST_F(IoDeepWalks_Tests, WatchTreeOfTheDeepestTreeOnASmallStack) {
    const std::string root = sub("w");
    const size_t levels = deep_tree::deepest(root, "d");
    chain(root, levels, false);
    std::vector<std::string> added;
    std::string too_long = "?";
    on_stack([&] {
        too_long = io::detail::watch_tree(root, [&](const std::string& d) {
            added.push_back(d);
            return 0;
        });
    }, Stack);
    std::vector<std::string> expected{root};
    for (size_t i = 1; i <= levels; ++i) {
        expected.push_back(deep_tree::chain_path(root, i, "d"));
    }
    EXPECT_EQ(added, expected);
    EXPECT_EQ(too_long, "");
}

// Past what a path can name: the directory the system refuses to watch
// (its path too long, as inotify_add_watch refuses it; access(2) stands for
// it here) is given back, never passed over in silence (DESIGN 550)
TEST_F(IoDeepWalks_Tests, WatchTreePastWhatAPathNames) {
    const std::string root = sub("w");
    const size_t levels = deep_tree::deepest(root, "d");
    chain(root, levels + 2, false);
    std::vector<std::string> added;
    std::string too_long;
    on_stack([&] {
        too_long = io::detail::watch_tree(root, [&](const std::string& d) {
            added.push_back(d);
            return ::access(d.c_str(), F_OK) == 0 ? 0 : errno;
        });
    }, Stack);
    EXPECT_EQ(added.size(), levels + 2);   // the root, the levels, and the one refused
    EXPECT_EQ(too_long, deep_tree::chain_path(root, levels + 1, "d"));
}

// ---------------------------------------------------------------- io::glob, glob_pattern, path::glob

TEST_F(IoDeepWalks_Tests, GlobOverTheDeepestTreeOnASmallStack) {
    const std::string root = sub("g");
    const size_t levels = deep_tree::deepest(root, "d", "leaf");
    chain(root, levels);
    const std::string leaf = deep_tree::chain_path(root, levels, "d") + "/leaf";
    std::vector<std::string> star, all, literal, wild, classes, plain;
    on_stack([&] {
        star = texts(io::glob(string(root + "/**/leaf")).value());                          // `**`: the whole tree listed
        all = texts(io::glob(string(root + "/**")).value());
        literal = texts(io::glob(string(leaf)).value());                                    // a step a component
        wild = texts(io::glob(string(root + repeat("/*", levels) + "/*")).value());         // a listing a step
        classes = texts(io::path::glob(string(root + repeat("/[d]", levels) + "/lea?")).value());
        plain = texts(io::path::glob(string(root + repeat("/*", levels) + "/*")).value());
    }, Stack);
    EXPECT_EQ(star, std::vector<std::string>{leaf});
    std::vector<std::string> expected{root + "/"};   // "a/**": the directory itself with its slash, then all under it, sorted
    for (const auto& p : chain_walk(root, levels)) {
        expected.push_back(p);
    }
    std::sort(expected.begin(), expected.end());
    EXPECT_EQ(all, expected);
    EXPECT_EQ(literal, std::vector<std::string>{leaf});
    EXPECT_EQ(wild, std::vector<std::string>{leaf});
    EXPECT_EQ(classes, std::vector<std::string>{leaf});
    EXPECT_EQ(plain, std::vector<std::string>{leaf});
}

// Patterns of 10 000 components and more: 10 000 `**`, each standing for no
// directory in a directory that has none, and the file found; components
// that name nothing, walked as far as they go; a level of the match a `**`
TEST_F(IoDeepWalks_Tests, GlobPatternsOfTenThousandComponentsOnASmallStack) {
    const std::string root = sub("p");
    ASSERT_TRUE(io::write_file(string(root + "/x"), "x"));
    const std::string stars = repeat("**/", 10000);
    std::vector<std::string> found, literal, wild, plain_wild, plain_named;
    bool matches[8] = {};
    on_stack([&] {
        found = texts(io::glob(string(root + "/" + stars + "x")).value());
        // a path past PATH_MAX whose first element is not there names
        // nothing, as its wildcard form matches nothing (Go, Python)
        literal = texts(io::glob(string(root + "/" + repeat("a/", 10000) + "x")).value());
        wild = texts(io::glob(string(root + "/" + repeat("*/", 10000) + "x")).value());
        plain_wild = texts(io::path::glob(string(root + "/" + repeat("a*/", 10000) + "x")).value());
        plain_named = texts(io::path::glob(string(root + repeat("/[x]", 1) + repeat("/*", 9999))).value());
        // `**` over any number of components, none hidden: derived from the
        // definition, the path's last component against "x" alone
        io::glob_pattern p{string(stars + "x")};
        matches[0] = p.match(string("x"));
        matches[1] = p.match(string("a/b/x"));
        matches[2] = p.match(string("a/b/y"));
        matches[3] = p.match(string(".h/x"));
        matches[4] = p.match(string(repeat("a/", 40) + "y"));                         // every split tried, each once
        matches[5] = io::glob_pattern(string(stars + "x"), {.hidden = true}).match(string(".h/x"));
        matches[6] = io::glob_pattern(string(repeat("**/a/", 50) + "b")).match(string(repeat("a/", 50) + "b"));
        matches[7] = io::glob_pattern(string(repeat("**/a/", 50) + "b")).match(string(repeat("a/", 49) + "b"));
    }, Stack);
    EXPECT_EQ(found, std::vector<std::string>{root + "/x"});
    EXPECT_TRUE(literal.empty());
    EXPECT_TRUE(wild.empty());
    EXPECT_TRUE(plain_wild.empty());
    EXPECT_TRUE(plain_named.empty());   // x is a file: nothing under it
    EXPECT_TRUE(matches[0]);
    EXPECT_TRUE(matches[1]);
    EXPECT_FALSE(matches[2]);
    EXPECT_FALSE(matches[3]);
    EXPECT_FALSE(matches[4]);
    EXPECT_TRUE(matches[5]);
    EXPECT_TRUE(matches[6]);    // 50 "a" components for 50 "a" of the pattern, each `**` none
    EXPECT_FALSE(matches[7]);   // one "a" short
}

// Past what a path can name: io::glob and path::glob fail with ENAMETOOLONG
// naming the first directory they cannot enter, where they gave nothing
// for it (DESIGN 550)
TEST_F(IoDeepWalks_Tests, GlobPastWhatAPathNames) {
    const std::string root = sub("g");
    const size_t levels = deep_tree::deepest(root, "d");
    chain(root, levels + 2);
    const std::string refused = deep_tree::chain_path(root, levels + 1, "d");
    const std::string leaf = deep_tree::chain_path(root, levels + 2, "d") + "/leaf";
    on_stack([&] {
        auto star = io::glob(string(root + "/**/leaf"));
        auto wild = io::glob(string(root + repeat("/*", levels + 2) + "/leaf"));
        auto plain = io::path::glob(string(root + repeat("/*", levels + 2) + "/*"));
        for (auto* r : {&star, &wild, &plain}) {
            ASSERT_FALSE(*r);
            EXPECT_EQ(r->error().code(), std::errc::filename_too_long);
            EXPECT_EQ(std::string(r->error().path().as_string_view()), refused);
            EXPECT_EQ(std::string(r->error().op().as_string_view()), "glob");
        }
        // a literal pattern past PATH_MAX: the leaf that is there refused
        // the same way, one that is not there no match, as the wildcards'
        auto there = io::glob(string(leaf));
        auto plain_there = io::path::glob(string(leaf));
        for (auto* r : {&there, &plain_there}) {
            ASSERT_FALSE(*r);
            EXPECT_EQ(r->error().code(), std::errc::filename_too_long);
            EXPECT_EQ(std::string(r->error().path().as_string_view()), leaf);
        }
        const std::string missing = deep_tree::chain_path(root, levels + 2, "d") + "/none";
        EXPECT_TRUE(texts(io::glob(string(missing)).value()).empty());
        EXPECT_TRUE(texts(io::path::glob(string(missing)).value()).empty());
        EXPECT_TRUE(texts(io::glob(string(deep_tree::chain_path(root, levels + 2, "d") + "/no/*")).value()).empty());
    }, Stack);
}

// A name longer than NAME_MAX cannot be there (the system refuses it with
// ENAMETOOLONG, as a path past PATH_MAX): a literal pattern of one names
// nothing, as Go's and Python's glob have it
TEST_F(IoDeepWalks_Tests, GlobOfANameLongerThanAFileNameIsEmpty) {
    const std::string root = sub("n");
    const std::string name(300, 'x');
    auto in_dir = io::glob(string(root + "/" + name));
    ASSERT_TRUE(in_dir) << std::string(in_dir.error().message().as_string_view());
    EXPECT_TRUE(in_dir->empty());
    auto plain = io::path::glob(string(name));
    ASSERT_TRUE(plain) << std::string(plain.error().message().as_string_view());
    EXPECT_TRUE(plain->empty());
    auto plain_in_dir = io::path::glob(string(root + "/" + name));
    ASSERT_TRUE(plain_in_dir);
    EXPECT_TRUE(plain_in_dir->empty());
}

// Whether a path past PATH_MAX is there, counted in directories opened: a
// parent the system takes by its path (a directory just listed) is one open
// and the last element's stat; a parent past it too, the walk an element at
// a time from the root (one open for the parent's try, one for the root,
// one an element of the path above the last)
TEST_F(IoDeepWalks_Tests, WhetherAPathPastTheLimitIsThereCountsItsOpens) {
    const std::string root = sub("t");
    const size_t levels = deep_tree::deepest(root, "d");
    chain(root, levels + 2);
    const std::string missing(40, 'm');
    size_t opens = 0;
    EXPECT_FALSE(io::path::detail::there_by_elements(deep_tree::chain_path(root, levels, "d") + "/" + missing, &opens));
    EXPECT_EQ(opens, 1u);
    size_t root_elements = 0;
    for (size_t at = 0; at < root.size(); ++at) {
        root_elements += root[at] != '/' && (at == 0 || root[at - 1] == '/');
    }
    opens = 0;
    EXPECT_FALSE(io::path::detail::there_by_elements(deep_tree::chain_path(root, levels + 2, "d") + "/" + missing, &opens));
    EXPECT_EQ(opens, 2 + root_elements + levels + 2);
    opens = 0;
    EXPECT_TRUE(io::path::detail::there_by_elements(deep_tree::chain_path(root, levels + 2, "d") + "/leaf", &opens));
    EXPECT_EQ(opens, 2 + root_elements + levels + 2);
}

// ---------------------------------------------------------------- the search over `**`, counted

// 10 000 runs of one part between `**`, on a thread of 128 KB: each run is
// tried where the run before it ended, at most once a component of the path
// (fuzz-caps). A path of 40 "a" and "b/x" never matches (the first run, "b",
// is tried at the 40 components before the tail "b/x" and found at none):
// 40 tries, where the search kept a bit for each pair of a `**` and a
// component before (10 000 x 43 bits; 252 MB for the fuzzing's 300 KB
// pattern) and tried 42 + 9 999 x 903 of them. A path of 10 000 "b" and "x"
// matches with one try a run: 9 999
TEST_F(IoDeepWalks_Tests, TenThousandDoubleStarsTryEachRunOnceAComponent) {
    io::glob_pattern p{string(repeat("**/b/", 10000) + "x")};
    const auto& a = io::detail::GlobAccess::state(p).alternatives[0];
    ASSERT_EQ(a.parts.size(), 20001u);
    auto names_of = [](const std::string& path) {
        std::vector<io::detail::GlobName> names;
        for (size_t at = 0; at < path.size(); at += 2) {
            names.push_back(io::detail::GlobName{uint32_t(at), 1});
        }
        return names;
    };
    const std::string missing = repeat("a/", 40) + "b/x";
    const auto names = names_of(missing);
    ASSERT_EQ(names.size(), 42u);
    size_t tries = 0;
    bool matched = true;
    on_stack([&] { matched = io::detail::glob_match_stars(a, missing, names, false, false, &tries); }, Stack);
    EXPECT_FALSE(matched);
    EXPECT_EQ(tries, 40u);
    const std::string found = repeat("b/", 10000) + "x";
    const auto all = names_of(found);
    tries = 0;
    on_stack([&] { matched = io::detail::glob_match_stars(a, found, all, false, false, &tries); }, Stack);
    EXPECT_TRUE(matched);
    EXPECT_EQ(tries, 9999u);
}

// ---------------------------------------------------------------- remove_all

// A chain deeper than a path can name, 1000 levels at least, removed on a
// thread of 128 KB: through descriptors, a level an element of an explicit
// stack (the recursion of std::filesystem::remove_all it replaces went down
// a call a level, past the end of the stack). Not deeper: macOS makes and
// removes a level in time that grows with the depth (5 s for 1400 levels)
TEST_F(IoDeepWalks_Tests, RemoveAllPastWhatAPathNamesOnASmallStack) {
    const std::string root = sub("r");
    const size_t levels = std::max<size_t>(1000, deep_tree::deepest(root, "d", "leaf") + 50);
    ASSERT_TRUE(deep_tree::make_chain(root, levels, "d", "leaf"));
    bool removed = false;
    on_stack([&] { removed = bool(io::remove_all(string(root))); }, Stack);
    EXPECT_TRUE(removed);
    EXPECT_FALSE(io::exists(string(root)));
    if (io::exists(string(root))) {
        deep_tree::remove_chain(root, levels, "d");
    }
}

// The descriptors held: the deepest levels' alone, whatever the depth. A
// chain of 300 levels removed under a limit of 48 descriptors more than the
// process has open (a descriptor a level, as before, ran out at 48). In a
// child process of its own (gtest's threadsafe death test: the program
// started again), so that the lowered limit meets no thread of another test
TEST_F(IoDeepWalks_Tests, RemoveAllHoldsFewDescriptors) {
    GTEST_FLAG_SET(death_test_style, "threadsafe");
    const std::string root = sub("r");
    ASSERT_TRUE(deep_tree::make_chain(root, 300, "d", "leaf"));
    EXPECT_EXIT({
        struct rlimit low;
        if (::getrlimit(RLIMIT_NOFILE, &low) != 0) {
            std::_Exit(3);
        }
        int highest = 0;
        for (int fd = 0; fd < 4096; ++fd) {
            if (::fcntl(fd, F_GETFD) != -1) {
                highest = fd;
            }
        }
        low.rlim_cur = rlim_t(highest + 1 + 48);
        if (::setrlimit(RLIMIT_NOFILE, &low) != 0) {
            std::_Exit(3);
        }
        const bool removed = bool(io::remove_all(string(root)));
        const bool gone = !io::exists(string(root));
        (void)io::remove_all(string(_dir));   // the child's own directory, TearDown not reached
        std::_Exit(removed ? (gone ? 0 : 2) : 1);
    }, testing::ExitedWithCode(0), "");
}

// A link given as the path, with separators after it or without: the link
// removed, never its target ("link/" names the target to the system, which
// std::filesystem::remove_all emptied and removed)
TEST_F(IoDeepWalks_Tests, RemoveAllOfALinkRemovesTheLinkAlone) {
    const std::string target = sub("target"), link = _dir + "/link";
    ASSERT_TRUE(io::write_file(string(target + "/f"), "x"));
    for (const std::string& given : {link + "/", link + "//", link}) {
        ASSERT_EQ(::symlink(target.c_str(), link.c_str()), 0);
        EXPECT_TRUE(io::remove_all(string(given))) << given;
        struct ::stat st;
        EXPECT_NE(::lstat(link.c_str(), &st), 0) << given;
        EXPECT_TRUE(io::exists(string(target + "/f"))) << given;
    }
}

// Go's RemoveAll: everything that can be removed is, and the error is the
// first met (EACCES of the file in a directory that may not be written),
// not the ENOTEMPTY of the directories above it; a link is removed, its
// target kept (a process that may write anything, root, removes it all:
// skipped then)
TEST_F(IoDeepWalks_Tests, RemoveAllRemovesWhatItCanAndGivesTheFirstError) {
    if (::geteuid() == 0) {
        GTEST_SKIP() << "root writes a directory of mode 0500";
    }
    const std::string root = sub("r"), kept = sub("kept");
    for (const char* d : {"a", "a/locked", "b"}) {
        ASSERT_EQ(::mkdir((root + "/" + d).c_str(), 0755), 0);
    }
    for (const char* f : {"a/locked/f", "a/z", "b/g"}) {
        ASSERT_TRUE(io::write_file(string(root + "/" + f), "x"));
    }
    ASSERT_TRUE(io::write_file(string(kept + "/k"), "x"));
    ASSERT_EQ(::symlink(kept.c_str(), (root + "/link").c_str()), 0);
    ASSERT_EQ(::chmod((root + "/a/locked").c_str(), 0500), 0);
    auto r = io::remove_all(string(root));
    ASSERT_EQ(::chmod((root + "/a/locked").c_str(), 0755), 0);
    ASSERT_FALSE(r);
    EXPECT_EQ(r.error().code(), std::errc::permission_denied);
    EXPECT_EQ(std::string(r.error().path().as_string_view()), root);
    EXPECT_EQ(std::string(r.error().op().as_string_view()), "remove_all");
    EXPECT_EQ(walk_of(root), (std::vector<std::string>{root + "/a", root + "/a/locked", root + "/a/locked/f"}));
    EXPECT_TRUE(io::exists(string(kept + "/k")));
    EXPECT_TRUE(io::remove_all(string(root)));
    EXPECT_FALSE(io::exists(string(root)));
}

#endif
