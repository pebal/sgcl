//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The fixes of io's module review (DESIGN 996, 997) that change the API, so
// that their tests do not compile on the code before them: io::fs::close()
// (C6), the handle protocol of follower, fs_file, line_editor and progress
// (D2), path::split's pieces (D3), follower::path() as the string it keeps
// (D7), line_editor::columns() (D8), and watch_text_files' watch started
// before its first reading (996).
#if !defined(_WIN32)

#include <tests/types.h>
#include <tests/common/eventually.h>
#include <tests/common/temp_dir.h>
#include <tests/io/fsevents_net.h>
#include <src/io/watch_snapshot.h>   // detail::text_files_watch_started
#include <sgcl/async.h>
#include <sgcl/io.h>

#include <dirent.h>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <type_traits>
#include <vector>
#include <unistd.h>

namespace {
    namespace io = sgcl::io;
    namespace async = sgcl::async;
    using sgcl::string;
    using sgcl::string_slice;
    using test_wait::eventually;

    std::string_view sv(std::string_view v) {
        return v;
    }

    int descriptors() {
        int n = 0;
        DIR* d = ::opendir("/dev/fd");
        if (!d) {
            return -1;
        }
        while (::readdir(d)) {
            ++n;
        }
        ::closedir(d);
        return n;
    }

    // D2: the handles of io take part in the atomics by their word
    static_assert(sgcl::req::handle<io::follower>);
    static_assert(sgcl::req::handle<io::fs_file>);
    static_assert(sgcl::req::handle<io::line_editor>);
    static_assert(sgcl::req::handle<io::progress>);
    static_assert(std::equality_comparable<io::line_editor>);
    static_assert(std::equality_comparable<io::progress>);

    // D7: the path a follower keeps, not a copy of it
    static_assert(std::is_same_v<decltype(std::declval<const io::follower&>().path()), const string&>);

    // D3: two pieces of the argument's owner, in the pair of DESIGN 978
    static_assert(std::is_same_v<decltype(io::path::split(std::declval<const string&>())), sgcl::pair<string_slice, string_slice>>);
    static_assert(std::is_same_v<decltype(io::path::split(std::declval<const string_slice&>())), sgcl::pair<string_slice, string_slice>>);
}

// ------------------------------------------------------------ C6: io::fs::close

// 200 dir_fs made and dropped held 200 descriptors until the collector ran
// (the review's probe df.cpp printed 4 -> 204); a closed one holds none
TEST(IoFsClose_Tests, ADirFsClosedLetsGoOfItsDescriptor) {
    sgcl_test::TempDir dir("sgcl-fs-close");
    const string root(dir.str());
    ASSERT_TRUE(io::write_file(io::path::join(root, "x"), "x"));
    const int before = descriptors();
    off_frame([&] {
        for (int i = 0; i < 200; ++i) {
            auto t = io::dir_fs(root);
            ASSERT_TRUE(t);
            EXPECT_TRUE(t->exists("x"));
            EXPECT_TRUE(t->close());
        }
    });
    EXPECT_LE(descriptors(), before + 4);   // 200 held before the close existed
}

// After close() every call of a dir_fs answers EBADF, as a closed fs_file;
// the value stays what it was; a second close does nothing; a file opened
// before stays open
TEST(IoFsClose_Tests, EveryCallAfterCloseIsEbadf) {
    sgcl_test::TempDir dir("sgcl-fs-closed");
    const string root(dir.str());
    ASSERT_TRUE(io::write_file(io::path::join(root, "x"), "xyz"));
    ASSERT_TRUE(io::mkdir(io::path::join(root, "d")));
    auto opened = io::dir_fs(root);
    ASSERT_TRUE(opened);
    const io::fs t = *opened;
    const io::fs copy = t;
    auto file = t.open_file(string("x"));
    ASSERT_TRUE(file);
    ASSERT_TRUE(t.close());
    EXPECT_TRUE(bool(t));
    EXPECT_TRUE(t == copy);
    auto ebadf = [](const auto& r, const char* what) {
        EXPECT_FALSE(r) << what;
        if (!r) {
            EXPECT_EQ(r.error().code(), std::errc::bad_file_descriptor) << what << ": " << r.error().message();
        }
    };
    ebadf(t.stat("x"), "stat");
    EXPECT_FALSE(t.exists("x"));
    ebadf(t.read_dir("."), "read_dir");
    ebadf(t.read_file("x"), "read_file");
    ebadf(t.read_text("x"), "read_text");
    ebadf(t.open("x"), "open");
    ebadf(t.write_file("y", string("y")), "write_file");
    ebadf(t.mkdir("e"), "mkdir");
    ebadf(t.mkdir_all("e/f"), "mkdir_all");
    ebadf(t.remove("x"), "remove");
    ebadf(t.rename("x", "z"), "rename");
    ebadf(t.rename("x", "z", true), "rename replace");
    ebadf(t.resolve("x"), "resolve");
    ebadf(t.lstat("x"), "lstat");
    ebadf(t.read_link("x"), "read_link");
    ebadf(t.symlink(string("x"), "l"), "symlink");
    ebadf(t.link("x", "h"), "link");
    ebadf(t.open_file(string("x")), "open_file");
    ebadf(t.set_info("x", {.mode = io::permissions(0600)}), "set_info");
    ebadf(t.space("."), "space");
    ebadf(t.sub(string("d")).stat("."), "sub");
    ebadf(copy.stat("x"), "a copy");
    EXPECT_TRUE(t.close());   // a second close
    // the disk itself untouched, the file opened before still readable
    EXPECT_TRUE(io::exists(io::path::join(root, "x")));
    sgcl::byte b[3];
    auto r = file->read_at(b, 0);
    ASSERT_TRUE(r) << r.error().message();
    EXPECT_EQ(*r, 3u);
    EXPECT_TRUE(file->close());
}

// sub, overlay and mapped_fs close the trees they stand on; memory_fs and
// embedded_fs hold nothing of the system and go on as they were
TEST(IoFsClose_Tests, TheTreesOverATreeCloseIt) {
    sgcl_test::TempDir dir("sgcl-fs-close-over");
    const string root(dir.str());
    ASSERT_TRUE(io::mkdir(io::path::join(root, "d")));
    ASSERT_TRUE(io::write_file(io::path::join(root, "d/x"), "x"));
    auto make = [&] {
        auto t = io::dir_fs(root);
        EXPECT_TRUE(t);
        return *t;
    };
    {
        io::fs base = make();
        io::fs sub = base.sub(string("d"));
        ASSERT_TRUE(sub.close());
        EXPECT_EQ(error_of(base.stat("d")).code(), std::errc::bad_file_descriptor);
    }
    {
        io::fs lower = make();
        io::fs upper = io::memory_fs();
        io::fs both = io::overlay(upper, lower);
        ASSERT_TRUE(both.write_file("u", string("u")));
        ASSERT_TRUE(both.close());
        EXPECT_EQ(error_of(lower.stat("d")).code(), std::errc::bad_file_descriptor);
        EXPECT_TRUE(upper.exists("u"));   // memory: nothing to let go of
    }
    {
        io::fs base = make();
        io::fs mapped = io::mapped_fs(base, [](io::fs_op, const string&) { return sgcl::decision<string>::allow(); });
        ASSERT_TRUE(mapped.close());
        EXPECT_EQ(error_of(base.stat("d")).code(), std::errc::bad_file_descriptor);
        EXPECT_EQ(error_of(mapped.stat("d")).code(), std::errc::bad_file_descriptor);
    }
    io::fs memory = io::memory_fs();
    ASSERT_TRUE(memory.write_file("m", string("m")));
    EXPECT_TRUE(memory.close());
    EXPECT_EQ(value_of(memory.read_text("m")), "m");
    // an empty value throws as its every call does (DESIGN 781)
    EXPECT_THROW((void)io::fs().close(), std::logic_error);
}

// A close while calls run leaves the descriptor to the last of them: no
// call meets it closed (or reused) under it, every call after the close
// answers EBADF, and the descriptor is let go of once they end
TEST(IoFsClose_Tests, ACloseBesideCallsInProgress) {
    sgcl_test::TempDir dir("sgcl-fs-close-race");
    const string root(dir.str());
    for (int i = 0; i < 16; ++i) {
        ASSERT_TRUE(io::write_file(io::path::join(root, "f" + std::to_string(i)), "x"));
    }
    const int before = descriptors();
    std::atomic<int> wrong{0};
    off_frame([&] {
        auto t = io::dir_fs(root);
        ASSERT_TRUE(t);
        const io::fs tree = *t;
        std::atomic<bool> go{false};
        std::vector<std::thread> threads;
        for (int k = 0; k < 4; ++k) {
            threads.emplace_back([&tree, &go, &wrong] {
                while (!go.load()) {
                }
                for (int i = 0; i < 2000; ++i) {
                    auto r = tree.read_dir(".");
                    if (r ? r->size() != 16 : r.error().code() != std::errc::bad_file_descriptor) {
                        wrong.fetch_add(1);
                    }
                }
            });
        }
        go = true;
        EXPECT_TRUE(tree.close());
        for (auto& th : threads) {
            th.join();
        }
    });
    EXPECT_EQ(wrong.load(), 0);
    EXPECT_LE(descriptors(), before + 4);
}

// --------------------------------------------- D2: handles in the atomics, ==

TEST(IoReviewHandles_Tests, AnAtomicOfEachHandleByIdentity) {
    sgcl_test::TempDir dir("sgcl-handles");
    const string p = io::path::join(string(dir.str()), "f");
    ASSERT_TRUE(io::write_file(p, "x\n"));
    auto f = io::follow(p);
    ASSERT_TRUE(f);
    sgcl::atomic<io::follower> af(*f);   // no default: a follower is made by follow() alone
    EXPECT_TRUE(af.load() == *f);
    auto g = io::follow(p);
    ASSERT_TRUE(g);
    EXPECT_TRUE(af.exchange(*g) == *f);
    EXPECT_TRUE(af.load() == *g);
    g->close();
    f->close();

    auto t = io::dir_fs(string(dir.str()));
    ASSERT_TRUE(t);
    auto file = t->open_file(string("f"));
    ASSERT_TRUE(file);
    sgcl::atomic<io::fs_file> afile;
    afile.store(*file);
    EXPECT_TRUE(afile.load() == *file);
    EXPECT_TRUE(file->close());
    EXPECT_TRUE(t->close());

    io::line_editor ed;
    io::line_editor other;
    EXPECT_TRUE(ed == ed);
    EXPECT_FALSE(ed == other);
    sgcl::atomic<io::line_editor> aed;
    aed.store(ed);
    EXPECT_TRUE(aed.load() == ed);
    EXPECT_TRUE(aed.exchange(other) == ed);

    io::progress bar(10, {.fd = -1});
    io::progress copy = bar;
    EXPECT_TRUE(bar == copy);
    EXPECT_FALSE(bar == io::progress(10, {.fd = -1}));
    sgcl::atomic<io::progress> abar;
    abar.store(bar);
    abar.load().add(3);
    EXPECT_EQ(bar.done(), 3u);
}

// An atomic made with nothing holds the handle's own default (core's
// atomic of a handle): an fs_file that is none, throwing the logic_error of
// an empty handle (DESIGN 1100); a line
// editor and a progress bar that work. No null word reaches a handle of
// these types; a follower has no default (follow() makes it)
TEST(IoReviewHandles_Tests, AnAtomicMadeWithNothingHoldsTheDefault) {
    const io::fs_file file = sgcl::atomic<io::fs_file>().load();
    EXPECT_FALSE(bool(file));
    sgcl::byte b[3];
    EXPECT_THROW((void)file.read_at(b, 0), std::logic_error);

    io::line_editor ed = sgcl::atomic<io::line_editor>().load();
    ed.add_history(string("x"));
    ASSERT_EQ(ed.history().size(), 1u);
    ed.clear_history();
    EXPECT_TRUE(ed.history().empty());

    io::progress bar = sgcl::atomic<io::progress>().load();
    bar.add(2);
    EXPECT_EQ(bar.done(), 2u);
    EXPECT_EQ(bar.total(), 0u);
}

// RULES §11.10: an object of the program holds a line editor whose state
// (its completion) holds that object; after a collection nothing of either
// is alive. A follower's, an fs_file's and a progress's state hold no value
// of the program's that could reach back
TEST(IoReviewHandles_Tests, ALineEditorInACycleIsCollected) {
    struct Holder {
        sgcl::optional<io::line_editor> editor;
    };
    sgcl::weak_ptr<Holder> gone;
    off_frame([&] {
        sgcl::tracked_ptr<Holder> h = sgcl::make_tracked<Holder>();
        io::line_editor_options o;
        o.complete = [h](sgcl::string_view, size_t) { return sgcl::vector<string>(); };
        h->editor.emplace(o);
        gone = h;
    });
    sgcl::collector::force_collect(true);
    EXPECT_TRUE(gone.expired());
}

// ------------------------------------------------------ D3: path::split's pieces

TEST(IoReviewPath_Tests, SplitGivesPiecesOfItsArgument) {
    const string s("a/b/c.txt");
    auto [d, f] = io::path::split(s);
    EXPECT_EQ(sv(d), "a/b/");
    EXPECT_EQ(sv(f), "c.txt");
    EXPECT_EQ(d.data(), s.data());       // the same owner's bytes, no copy
    EXPECT_EQ(f.data(), s.data() + 4);
    const string_slice piece = s.as_slice(2);   // "b/c.txt"
    auto [d2, f2] = io::path::split(piece);
    EXPECT_EQ(sv(d2), "b/");
    EXPECT_EQ(sv(f2), "c.txt");
    EXPECT_EQ(d2.data(), s.data() + 2);
    // no separator: a file alone; a trailing one: no file; empty: both empty
    auto [d3, f3] = io::path::split(string("c"));
    EXPECT_TRUE(d3.empty());
    EXPECT_EQ(sv(f3), "c");
    auto [d4, f4] = io::path::split("a/b/");
    EXPECT_EQ(sv(d4), "a/b/");
    EXPECT_TRUE(f4.empty());
    auto [d5, f5] = io::path::split("");
    EXPECT_TRUE(d5.empty());
    EXPECT_TRUE(f5.empty());
    auto [d6, f6] = io::path::split("/");
    EXPECT_EQ(sv(d6), "/");
    EXPECT_TRUE(f6.empty());
    // a literal makes one string at the call, which the pieces hold
    auto [d7, f7] = io::path::split("x/y");
    const string kept(d7);
    EXPECT_EQ(sv(kept), "x/");
    EXPECT_EQ(sv(f7), "y");
}

// ------------------------------------------------ D7, D8: the getters of a pair

TEST(IoReviewGetters_Tests, FollowerPathIsTheStringItKeeps) {
    sgcl_test::TempDir dir("sgcl-follow-path");
    const string p = io::path::join(string(dir.str()), "f");
    ASSERT_TRUE(io::write_file(p, "x\n"));
    auto f = io::follow(p);
    ASSERT_TRUE(f);
    EXPECT_EQ(&f->path(), &f->path());
    EXPECT_EQ(f->path(), p);
    EXPECT_EQ(f->path().data(), p.data());   // the string given, kept as the same object
    f->close();
}

TEST(IoReviewGetters_Tests, LineEditorColumns) {
    io::line_editor own;
    EXPECT_EQ(own.columns(), 80);   // the program's terminal before its first read
    io::buffer in;
    io::buffer out;
    io::line_editor ed(io::reader(in), io::writer(out), 100);
    EXPECT_EQ(ed.columns(), 100);
    ed.set_columns(132);
    EXPECT_EQ(ed.columns(), 132);
    ed.set_columns(0);
    EXPECT_EQ(ed.columns(), 2);   // as the drawing takes it
    ed.set_columns(-5);
    EXPECT_EQ(ed.columns(), 2);
    io::line_editor copy = ed;
    copy.set_columns(40);
    EXPECT_EQ(ed.columns(), 40);   // one editor
}

// ------------------------------- 996: watch_text_files' watch before its reading

namespace {
    std::string window_file;   // plain data, read by the hook

    void save_in_the_window() {
        const std::string part = window_file + ".part";
        (void)io::write_file(part, "two");
        (void)io::rename(part, window_file);
    }
}

// A save between the watch's start and the first reading is in the first
// version (the reading after it) or comes as an event; read before the
// start, as it was, it stayed unseen until another change
TEST(IoReviewTextFiles_Tests, ASaveBetweenTheStartAndTheFirstReadingIsSeen) {
    sgcl_test::TempDir dir("sgcl-text-window");
    const string d(dir.str());
    ASSERT_TRUE(io::write_file(io::path::join(d, "a.html"), "one"));
    window_file = std::string(io::path::join(d, "a.html").as_string_view());
    io::detail::text_files_watch_started.store(&save_in_the_window);
    async::stop_source stop;
    struct AtEnd {
        async::stop_source& s;
        ~AtEnd() {
            io::detail::text_files_watch_started.store(nullptr);
            s.request_stop();
        }
    } at_end{stop};
    auto files = io::watch_text_files(d, string("*.html"), {}, stop.token());
    io::detail::text_files_watch_started.store(nullptr);
    ASSERT_TRUE(files) << files.error().message();
    auto first = files->load();
    ASSERT_EQ(first->size(), 1u);
    EXPECT_EQ(first->begin()->second, "two");
    stop.request_stop();
    EXPECT_TRUE(eventually([&] { return files->closed(); }));
}

#endif
