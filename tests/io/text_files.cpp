//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// io::read_text_files and io::watch_text_files (DESIGN 614): the text files
// of a tree by a glob, over the disk, memory and files compiled in, with
// their limits; and the same files kept current after each save.
#include <tests/types.h>

#include <sgcl/io/text_files.h>
#include <src/io/watch_snapshot.h>   // watch_deliveries
#include <tests/common/memory_meter.h>
#include <tests/common/temp_dir.h>
#include <tests/io/fsevents_net.h>
#include <test_embedded.h>

#include <atomic>
#include <chrono>
#include <iterator>
#include <memory>
#include <stdexcept>
#include <string>
#include <thread>

#include <sys/stat.h>

using namespace std::chrono_literals;

namespace {
    io::fs tree_of(std::initializer_list<std::pair<const char*, const char*>> files) {
        io::fs t = io::memory_fs();
        for (auto& [name, text] : files) {
            std::string n = name;
            size_t slash = n.rfind('/');
            if (slash != std::string::npos) {
                EXPECT_TRUE(t.mkdir_all(string(n.substr(0, slash))));
            }
            EXPECT_TRUE(t.write_file(string(name), string(text)));
        }
        return t;
    }

    // A condition met within a safety net, 30 s unless given, polled: what
    // is waited on is the condition, the time only bounds a defect
    template<class F>
    bool eventually(F f, std::chrono::steady_clock::duration net = 30s) {
        auto deadline = std::chrono::steady_clock::now() + net;
        while (std::chrono::steady_clock::now() < deadline) {
            if (f()) {
                return true;
            }
            std::this_thread::sleep_for(5ms);
        }
        return f();
    }

    // A tree of one file, a.txt, whose stat says 1 byte and whose reading
    // gives `size` (a file appended to since its stat): every byte it
    // hands out, by read_file or by a reader, counted in `served`
    struct GrowingFs {
    public:
        using families = sgcl::families<io::family::file_system>;

        size_t size = 0;
        size_t* served = nullptr;

        struct Reader {
        public:
            using families = sgcl::families<io::family::reader>;

            size_t left;
            size_t* served;

            expected<size_t, io::error> read(span<byte> b) {
                const size_t n = std::min(b.size(), left);
                for (size_t k = 0; k < n; ++k) {
                    b.data()[k] = byte('x');
                }
                left -= n;
                *served += n;
                return n;
            }
        };

        expected<io::file_info, io::error> stat(std::string_view name) const {
            io::file_info i;
            i.name = string(name);
            i.size = name == "." ? 0 : 1;
            i.type = name == "." ? io::file_type::directory : io::file_type::regular;
            return i;
        }
        expected<vector<io::directory_entry>, io::error> read_dir(std::string_view) const {
            vector<io::directory_entry> v;
            v.push_back(io::directory_entry{string("a.txt"), string("a.txt"), io::file_type::regular});
            return v;
        }
        expected<vector<byte>, io::error> read_file(std::string_view) const {
            *served += size;
            return vector<byte>(size, byte('x'));
        }
        expected<io::reader, io::error> open(std::string_view) const {
            return io::reader(Reader{size, served});
        }
    };

    struct IoTextFiles_Tests : testing::Test {
        std::string _dir;

        void SetUp() override {
            _dir = io::make_temp_dir(sgcl_test::temp_root_str(), "sgcl-text-files-*").value().str();
        }

        void TearDown() override {
            io::remove_all(string(_dir));
        }

        std::string at(const std::string& name) const {
            return _dir + "/" + name;
        }
    };
}

TEST(IoTextFiles, MatchesByTheGlobInNameOrder) {
    io::fs t = tree_of({{"layout.html", "L"}, {"a/page.html", "P"}, {"a/b/deep.html", "D"}, {"a/notes.txt", "N"},
                        {".hidden.html", "H"}, {"x.htm", "X"}});
    auto all = io::read_text_files(t, string("**/*.html"));
    ASSERT_TRUE(all) << all.error().message();
    ASSERT_EQ(all->size(), 3u);   // a wildcard takes no hidden name (glob_pattern's rule)
    auto i = all->begin();
    EXPECT_EQ(i->first, "a/b/deep.html");
    EXPECT_EQ(i->second, "D");
    ++i;
    EXPECT_EQ(i->first, "a/page.html");
    ++i;
    EXPECT_EQ(i->first, "layout.html");
    auto top = io::read_text_files(t, string("*.{html,htm}"));
    ASSERT_TRUE(top);
    EXPECT_EQ(top->size(), 2u);
    auto none = io::read_text_files(t, string("*.md"));
    ASSERT_TRUE(none);
    EXPECT_TRUE(none->empty());
}

TEST(IoTextFiles, NotUtf8IsNamed) {
    io::fs t = io::memory_fs();
    ASSERT_TRUE(t.write_file(string("good.txt"), string("ż")));
    const vector<byte> bad = {byte('a'), byte(0xC3), byte(0x28)};   // the file keeps its bytes: a managed buffer
    ASSERT_TRUE(t.write_file(string("bad.txt"), slice<const byte>(bad)));
    auto r = io::read_text_files(t, string("*.txt"));
    ASSERT_FALSE(r);
    EXPECT_TRUE(r.error().code() == io::errc::invalid_argument);
    EXPECT_EQ(r.error().path(), "bad.txt");
}

TEST(IoTextFiles, Limits) {
    io::fs t = io::memory_fs();
    for (int i : range(5)) {
        ASSERT_TRUE(t.write_file(string("f" + std::to_string(i)), string("12345")));
    }
    EXPECT_TRUE(io::read_text_files(t, string("*"), {.max_files = 5}));
    auto files = io::read_text_files(t, string("*"), {.max_files = 4});
    ASSERT_FALSE(files);
    // a limit passed is errc::limit_exceeded (RULES 5 "Nothing silent";
    // DESIGN 1034: invalid_argument, the flags' "invalid command line", before)
    EXPECT_TRUE(files.error().code() == io::errc::limit_exceeded);
    EXPECT_EQ(files.error().path(), "f4");   // the fifth, found before it is read
    EXPECT_TRUE(io::read_text_files(t, string("*"), {.max_bytes = 25}));
    auto bytes = io::read_text_files(t, string("*"), {.max_bytes = 24});
    ASSERT_FALSE(bytes);
    EXPECT_TRUE(bytes.error().code() == io::errc::limit_exceeded);
    EXPECT_EQ(bytes.error().path(), "f4");
    EXPECT_EQ(error_of(io::read_text_files(t, string("*"), {.max_files = 0, .max_bytes = 0})).code(), io::errc::limit_exceeded);
    auto zero = io::read_text_files(io::memory_fs(), string("*"), {.max_files = 0, .max_bytes = 0});
    ASSERT_TRUE(zero);
    EXPECT_TRUE(zero->empty());
}

// A file grown since its stat is read at most one byte past what
// max_bytes leaves, and refused there: it was read to its end first (a
// file being appended to read without bound). The stat says 1 byte, the
// file is 1 MiB, the limit 1 000 bytes: 1 001 read
TEST(IoTextFiles, AFileGrownSinceItsStatIsReadToTheLimitOnly) {
    size_t served = 0;
    sgcl::tracked_ptr<GrowingFs> grown = make_tracked<GrowingFs>(GrowingFs{size_t(1) << 20, &served});
    auto files = io::read_text_files(io::fs(grown), string("*.txt"), {.max_bytes = 1000});
    ASSERT_FALSE(files);
    EXPECT_TRUE(files.error().code() == io::errc::limit_exceeded);
    EXPECT_EQ(files.error().path(), "a.txt");
    EXPECT_LE(served, 1001u);
    // within the limit: read whole, though larger than its stat said
    served = 0;
    sgcl::tracked_ptr<GrowingFs> small = make_tracked<GrowingFs>(GrowingFs{700, &served});
    auto ok = io::read_text_files(io::fs(small), string("*.txt"), {.max_bytes = 1000});
    ASSERT_TRUE(ok) << ok.error().message();
    EXPECT_EQ(ok->begin()->second.size(), 700u);
    EXPECT_EQ(served, 700u);
}

namespace {
    // A tree whose files' readers count their opens and closes: ok.txt read
    // whole, err.txt failing at its second read, grown.txt larger than its
    // stat says (2 000 bytes against 1), bad.txt not UTF-8, throw.txt whose
    // reader throws at its second read (a program's reader)
    struct ClosingFs {
    public:
        using families = sgcl::families<io::family::file_system>;

        size_t* opened = nullptr;
        size_t* closed = nullptr;

        struct Reader {
        public:
            using families = sgcl::families<io::family::reader, io::family::closer>;

            std::string_view text;
            bool fails = false;
            size_t* closed = nullptr;
            bool throws = false;
            size_t at = 0;

            expected<size_t, io::error> read(span<byte> b) {
                if (throws && at > 0) {
                    throw std::runtime_error("a program's reader");
                }
                if (fails && at > 0) {
                    return sgcl::unexpected(io::error(std::make_error_code(std::errc::io_error), "read", "err.txt"));
                }
                const size_t n = std::min(b.size(), text.size() - at);
                for (size_t k = 0; k < n; ++k) {
                    b.data()[k] = byte(text[at + k]);
                }
                at += n;
                return n;
            }

            expected<void, io::error> close() {
                ++*closed;
                return {};
            }
        };

        static std::string_view text_of(std::string_view name) {
            static const std::string grown(2000, 'g');
            if (name == "grown.txt") {
                return grown;
            }
            if (name == "bad.txt") {
                return "\xff\xfe";
            }
            return "ok";
        }

        expected<io::file_info, io::error> stat(std::string_view name) const {
            io::file_info i;
            i.name = string(name);
            i.size = name == "." ? 0 : name == "grown.txt" ? 1 : text_of(name).size();
            i.type = name == "." ? io::file_type::directory : io::file_type::regular;
            return i;
        }
        expected<vector<io::directory_entry>, io::error> read_dir(std::string_view) const {
            vector<io::directory_entry> v;
            for (const char* n : {"bad.txt", "err.txt", "grown.txt", "ok.txt", "throw.txt"}) {
                v.push_back(io::directory_entry{string(n), string(n), io::file_type::regular});
            }
            return v;
        }
        expected<vector<byte>, io::error> read_file(std::string_view name) const {
            const std::string_view t = text_of(name);
            vector<byte> v;
            for (char c : t) {
                v.push_back(byte(c));
            }
            return v;
        }
        expected<io::reader, io::error> open(std::string_view name) const {
            ++*opened;
            return io::reader(Reader{text_of(name), name == "err.txt", closed, name == "throw.txt"});
        }
    };
}

// RULES 3.13 (DESIGN 1070): every file read is closed when its reading
// ends, on every way out of it, not left to its reader's collection: read
// whole, a read's error, a file grown past its stat (refused at the
// limit), a file that is not UTF-8, a reader that throws. On the old code
// no file was closed (the reader's descriptor waited for the collector),
// and with F1 alone not the one whose reader threw
TEST(IoTextFiles, EveryFileReadIsClosedOnEveryWayOut) {
    size_t opened = 0;
    size_t closed = 0;
    sgcl::tracked_ptr<ClosingFs> tree = make_tracked<ClosingFs>(ClosingFs{&opened, &closed});
    const io::fs fs(tree);
    auto ok = io::read_text_files(fs, string("ok.txt"));
    ASSERT_TRUE(ok) << ok.error().message();
    EXPECT_EQ(ok->begin()->second, "ok");
    EXPECT_EQ(opened, 1u);
    EXPECT_EQ(closed, 1u);
    auto err = io::read_text_files(fs, string("err.txt"));
    ASSERT_FALSE(err);
    EXPECT_TRUE(err.error().code() == std::errc::io_error);
    EXPECT_EQ(opened, 2u);
    EXPECT_EQ(closed, 2u);
    auto grown = io::read_text_files(fs, string("grown.txt"), {.max_bytes = 1000});
    ASSERT_FALSE(grown);
    EXPECT_TRUE(grown.error().code() == io::errc::limit_exceeded);
    EXPECT_EQ(opened, 3u);
    EXPECT_EQ(closed, 3u);
    auto bad = io::read_text_files(fs, string("bad.txt"));
    ASSERT_FALSE(bad);
    EXPECT_TRUE(bad.error().code() == io::errc::invalid_argument);
    EXPECT_EQ(opened, 4u);
    EXPECT_EQ(closed, 4u);
    // a throw out of the reading (a program's reader, DESIGN 1070 D2): the
    // file closed before it leaves
    EXPECT_THROW((void)io::read_text_files(fs, string("throw.txt")), std::runtime_error);
    EXPECT_EQ(opened, 5u);
    EXPECT_EQ(closed, 5u);
    // the limit on the count: a file past max_files is refused before it is opened
    auto all = io::read_text_files(fs, string("o*.txt"), {.max_files = 0});
    ASSERT_FALSE(all);
    EXPECT_EQ(opened, 5u);
    EXPECT_EQ(closed, 5u);
}

TEST(IoTextFiles, ABadPatternAndNoTree) {
    auto bad = io::read_text_files(io::memory_fs(), string("[a"));
    ASSERT_FALSE(bad);
    EXPECT_THROW((void)io::read_text_files(io::fs(), string("*")), std::logic_error);   // an empty fs: DESIGN 781
}

TEST(IoTextFiles, CompiledIn) {
    io::fs embedded = io::embedded_fs(test_embedded);
    auto html = io::read_text_files(embedded, string("**/*.html"));
    ASSERT_TRUE(html) << html.error().message();
    ASSERT_EQ(html->size(), 1u);
    EXPECT_EQ(html->begin()->first, "index.html");
    // a binary file read as text is refused, named
    auto all = io::read_text_files(embedded, string("**"));
    ASSERT_FALSE(all);
    EXPECT_EQ(all.error().path(), "binary.bin");
}

TEST_F(IoTextFiles_Tests, FromTheDisk) {
    ASSERT_TRUE(io::mkdir_all(string(at("t/mail"))));
    ASSERT_TRUE(io::write_file(string(at("t/mail/welcome.txt")), "hi {{ .name }}"));
    ASSERT_TRUE(io::write_file(string(at("t/x.bin")), "x"));
    auto tree = io::dir_fs(string(at("t")));
    ASSERT_TRUE(tree);
    auto files = io::read_text_files(*tree, string("**/*.txt"));
    ASSERT_TRUE(files) << files.error().message();
    ASSERT_EQ(files->size(), 1u);
    EXPECT_EQ(files->begin()->first, "mail/welcome.txt");
    EXPECT_EQ(files->begin()->second, "hi {{ .name }}");
}

// A save makes a new version; a reading that fails keeps the version before
// it and reaches on_error; a save that changes nothing makes none; the stop
// closes the watch. Waited on the watch's content, never on time: a file is
// saved as editors save it, written whole beside it and renamed over it,
// so that no reading sees it empty (io::write_file truncates, then writes:
// a reading between the two is a version of an empty file, which made
// "has changed" pass before the text was there, and the version counted
// after the bad save move). The stop is requested whatever the test's end
// (a failed ASSERT too), and the error count is shared with the callback,
// which the task may still call after the test returns. A save shows only
// after the system delivers its events, on macOS through FSEvents' daemon,
// which falls seconds to minutes behind while the machine's file-system
// work keeps it busy (a save of this test 10 s to its first callback, 250 s
// after another process made and removed 20 000 files, the library's part
// after the callback 20 ms; DESIGN 995), so a wait for a save has the system's
// net (tests/io/fsevents_net.h: 300 s), not the 30 s two runs under load
// spent waiting on the daemon. Its failure says which side was late, by the
// batches the system handed to the watches since the save
// (io::detail::watch_deliveries): on macOS none, the system's; some, and the
// files not read again, the library's. On Linux the count is the watch's
// task's read of inotify, so none names the task's wake or the kernel. The
// stop's end waits on the library alone
TEST_F(IoTextFiles_Tests, WatchedFiles) {
    ASSERT_TRUE(io::mkdir_all(string(at("t"))));
    auto save = [&](const char* name, const string& text) {
        const std::string part = at(std::string("t/.") + name + ".part");
        return io::write_file(string(part), text) && io::rename(string(part), string(at(std::string("t/") + name)));
    };
    ASSERT_TRUE(save("a.html", string("one")));
    async::stop_source stop;
    struct StopAtEnd {
        async::stop_source& s;
        ~StopAtEnd() {
            s.request_stop();
        }
    } stop_at_end{stop};
    sgcl::tracked_ptr errors = sgcl::make_tracked<std::atomic<int>>(0);   // shared with on_error, which the watch keeps
    io::watched_files_options o;
    o.coalesce = duration(std::chrono::milliseconds(20));
    o.on_error = [errors](const io::error&) { errors->fetch_add(1); };
    auto files = io::watch_text_files(string(at("t")), string("*.html"), o, stop.token());
    ASSERT_TRUE(files) << files.error().message();
    auto r = files->subscribe();
    EXPECT_EQ(r.load()->size(), 1u);
    EXPECT_EQ(r.load()->begin()->second, "one");
    auto holds = [&](size_t n, const char* first, const char* second = nullptr) {
        auto v = files->load();
        if (v->size() != n || v->begin()->second != first) {
            return false;
        }
        return !second || std::next(v->begin())->second == second;
    };
    // a save, then its showing waited for with the system's net
    auto saved = [&](const char* name, const string& text, auto done) -> testing::AssertionResult {
        const uint64_t delivered = io::detail::watch_deliveries.load();
        if (!save(name, text)) {
            return testing::AssertionFailure() << "the save of " << name << " failed";
        }
        if (eventually(done, sgcl_test::FsEventsNet)) {
            return testing::AssertionSuccess();
        }
        const uint64_t batches = io::detail::watch_deliveries.load() - delivered;
        if (batches == 0) {
#if defined(__linux__)
            // counted by the watch's task when it reads inotify (src/io/watch_snapshot.h): nothing read is the
            // kernel's or the task's wake, not to be told apart here (Linux: not run here)
            return testing::AssertionFailure() << "the save of " << name << ": nothing read from inotify within "
                                               << sgcl_test::FsEventsNet.count() << " s (the task's wake or the kernel)";
#else
            return testing::AssertionFailure() << "the save of " << name << ": the system delivered nothing to the watch within "
                                               << sgcl_test::FsEventsNet.count() << " s (FSEvents' daemon behind)";
#endif
        }
        return testing::AssertionFailure() << "the save of " << name << ": the system delivered " << batches
                                           << " batches and the files were not read again (the library's)";
    };
    ASSERT_TRUE(saved("a.html", string("two"), [&] { return holds(1, "two"); }));
    ASSERT_TRUE(saved("b.html", string("B"), [&] { return holds(2, "two", "B"); }));
    // not UTF-8: the error, and the version stays
    const uint64_t before = files->version();
    ASSERT_TRUE(saved("b.html", string("\xFF"), [&] { return errors->load() > 0; }));
    EXPECT_EQ(files->version(), before);
    EXPECT_TRUE(holds(2, "two", "B"));
    // fixed: a version again
    ASSERT_TRUE(saved("b.html", string("B2"), [&] { return holds(2, "two", "B2"); }));
    stop.request_stop();
    // the watch ends at the next change after the stop, or at once
    ASSERT_TRUE(eventually([&] {
        (void)io::write_file(string(at("t/c.txt")), "nudge");
        return files->closed();
    }));
}

// A FIFO that matches the pattern is refused by its type (stat) before
// anything opens it: its open would wait for a writer for good, and the
// reading with it (inside watch_text_files, a worker). Nothing writes to it
// here, so the old reading blocked
TEST_F(IoTextFiles_Tests, AFifoIsRefusedNotRead) {
    ASSERT_TRUE(io::mkdir_all(string(at("t"))));
    ASSERT_TRUE(io::write_file(string(at("t/a.txt")), "a"));
    ASSERT_EQ(::mkfifo(at("t/f.txt").c_str(), 0600), 0);
    auto tree = io::dir_fs(string(at("t")));
    ASSERT_TRUE(tree);
    auto files = io::read_text_files(*tree, string("*.txt"));
    ASSERT_FALSE(files);
    EXPECT_EQ(files.error().path(), "f.txt");
    EXPECT_TRUE(files.error().code() == io::errc::invalid_argument);
    // a pattern it does not match: read as before
    auto other = io::read_text_files(*tree, string("a.*"));
    ASSERT_TRUE(other) << other.error().message();
    EXPECT_EQ(other->size(), 1u);
}

TEST_F(IoTextFiles_Tests, WatchOfWhatIsNotThere) {
    EXPECT_FALSE(io::watch_text_files(string(at("missing")), string("*")));
    ASSERT_TRUE(io::mkdir_all(string(at("t"))));
    ASSERT_TRUE(io::write_file(string(at("t/a.txt")), string("\xFF")));
    auto bad = io::watch_text_files(string(at("t")), string("*.txt"));
    ASSERT_FALSE(bad);
    EXPECT_EQ(bad.error().path(), "a.txt");
}

// What a reading keeps grows with the files: per file of 64 bytes its text
// (a managed string, 80 bytes with its header), its name (16) and the map's
// node (two strings and three links: 64), about 160; the directory's
// listing is held while it is read (an entry's name and path and type: 48):
// a peak of about 210, bounded at 256. Allocated on the way and dropped:
// the read's room (the size + 1: 80 with malloc's rounding), the stat's
// name (16), about 290 in all, bounded at 352 (each about a fifth over).
// Measured (Debug): 209 peak, 289 allocated a file. Managed memory: counted
// in Debug; Release has no managed counter and skips
TEST(IoTextFiles, BytesAFile) {
    auto gen = [](size_t n) {
        io::fs t = io::memory_fs();
        for (size_t k = 0; k < n; ++k) {
            (void)t.write_file(string(std::to_string(1000000 + k) + ".txt"), string(std::string(64, 'x')));
        }
        return t;
    };
    auto f = [](const io::fs& t) { return io::read_text_files(t, string("*.txt"), {.max_files = 1 << 20}); };
    EXPECT_MEMORY_LINEAR(gen, f, memory_linearity::Options{.peak_per_unit = 256, .allocated_per_unit = 352});
}
