//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#include <sgcl/async/timeout.h>
#include <tests/types.h>
#include <tests/common/temp_dir.h>
#include <sgcl/async/reactor.h>

using namespace sgcl::async;

#include <atomic>
#include <chrono>
#include <climits>
#include <csignal>
#include <cstdlib>
#include <fcntl.h>
#include <stdexcept>
#include <string>
#include <string_view>
#include <sys/mman.h>
#include <thread>
#include <unistd.h>

namespace {
    using namespace sgcl::io;
    namespace io = sgcl::io;

    // A directory of its own per test, removed afterwards
    struct IoFile_Tests : testing::Test {
        // A std::string: the fixture is allocated by gtest with new, where a
        // tracked_ptr (a sgcl::string) may not live (The rules, 1)
        std::string _dir;

        void SetUp() override {
            auto d = make_temp_dir(sgcl_test::temp_root_str(), "sgcl-io-*");
            ASSERT_TRUE(d) << d.error().message();
            _dir = d->str();
        }

        void TearDown() override {
            io::remove_all(dir());
        }

        string dir() const {
            return string(_dir);
        }

        string at(const string& name) const {
            return path::join(dir(), name);
        }
    };

    std::string_view as_text(std::span<const byte> b) {
        return std::string_view(reinterpret_cast<const char*>(b.data()), b.size());
    }
}

TEST_F(IoFile_Tests, CreateWriteReadBack) {
    auto f = create(at("a.txt"));
    ASSERT_TRUE(f) << f.error().message();
    EXPECT_FALSE(f->is_nonblocking());
    EXPECT_EQ(f->path(), at("a.txt"));
    ASSERT_TRUE(f->write("hello\nworld\n"));
    EXPECT_EQ(value_of(f->tell()), 12u);
    ASSERT_TRUE(f->close());
    EXPECT_TRUE(f->is_closed());
    EXPECT_TRUE(f->close());   // again: nothing, no error
    auto again = f->write("x");
    ASSERT_FALSE(again);
    EXPECT_TRUE(again.error().is_closed());

    auto r = read_text(at("a.txt"));
    ASSERT_TRUE(r);
    EXPECT_EQ(std::string_view(*r), "hello\nworld\n");
    auto bytes = read_file(at("a.txt"));
    ASSERT_TRUE(bytes);
    EXPECT_EQ(bytes->size(), 12u);

    auto missing = io::open(at("nope"));
    ASSERT_FALSE(missing);
    EXPECT_TRUE(missing.error().is_not_found());
    EXPECT_EQ(missing.error().op(), "open");
    EXPECT_EQ(missing.error().path(), at("nope"));
}

TEST_F(IoFile_Tests, WriteFileAppendFileAndFlags) {
    ASSERT_TRUE(write_file(at("w"), "first"));
    ASSERT_TRUE(write_file(at("w"), "second"));   // truncated
    EXPECT_EQ(std::string_view(value_of(read_text(at("w")))), "second");
    ASSERT_TRUE(append_file(at("w"), " third"));
    EXPECT_EQ(std::string_view(value_of(read_text(at("w")))), "second third");
    ASSERT_TRUE(append_file(at("new"), "made"));   // created by append
    EXPECT_EQ(std::string_view(value_of(read_text(at("new")))), "made");
    auto excl = io::open(at("w"), open_flags::write | open_flags::create | open_flags::exclusive);
    ASSERT_FALSE(excl);
    EXPECT_TRUE(excl.error().is_exists());
    auto ro = io::open(at("w"));
    ASSERT_TRUE(ro);
    auto w = ro->write("x");
    ASSERT_FALSE(w);
    EXPECT_EQ(w.error().code(), std::errc::bad_file_descriptor);
    auto wo = io::open(at("absent"), open_flags::write);   // write without create
    ASSERT_FALSE(wo);
    EXPECT_TRUE(wo.error().is_not_found());
}

TEST_F(IoFile_Tests, SeekReadAtWriteAtTruncateStat) {
    auto f = io::open(at("s"), open_flags::read | open_flags::write | open_flags::create);
    ASSERT_TRUE(f);
    ASSERT_TRUE(f->write("0123456789"));
    EXPECT_EQ(value_of(f->size()), 10u);
    EXPECT_EQ(value_of(f->tell()), 10u);   // size() keeps the position
    ASSERT_TRUE(f->rewind());
    byte b[4];
    EXPECT_EQ(value_of(f->read_full(b)), 4u);
    EXPECT_EQ(as_text(b), "0123");
    EXPECT_EQ(value_of(f->seek(-2, seek_from::end)), 8u);
    EXPECT_EQ(value_of(f->read(b)), 2u);
    EXPECT_EQ(as_text(std::span<const byte>(b, 2)), "89");
    EXPECT_EQ(value_of(f->read_at(b, 3)), 4u);   // the position untouched
    EXPECT_EQ(as_text(b), "3456");
    EXPECT_EQ(value_of(f->tell()), 10u);
    std::string_view rep = "AB";
    EXPECT_EQ(value_of(f->write_at(std::as_bytes(std::span(rep)), 1)), 2u);
    ASSERT_TRUE(f->truncate(6));
    ASSERT_TRUE(f->sync());
    auto info = f->stat();
    ASSERT_TRUE(info);
    EXPECT_EQ(info->size, 6u);
    EXPECT_TRUE(info->is_regular());
    EXPECT_EQ(std::string_view(info->name), "s");
    EXPECT_EQ(std::string_view(value_of(read_text(at("s")))), "0AB345");
    ASSERT_TRUE(f->chmod(permissions(0600)));
    EXPECT_EQ(static_cast<unsigned>(value_of(io::stat(at("s"))).mode), 0600u);
}

TEST_F(IoFile_Tests, BufferedOverAFile) {
    {
        auto f = create(at("lines"));
        ASSERT_TRUE(f);
        buffered_writer w(*f);
        for (int i = 0; i < 5000; ++i) {
            ASSERT_TRUE(w.write(string("line " + std::to_string(i) + "\n")));
        }
        ASSERT_TRUE(w.close());   // flushes and closes the file
        EXPECT_TRUE(f->is_closed());
    }
    auto f = io::open(at("lines"));
    ASSERT_TRUE(f);
    buffered_reader r(*f);
    int n = 0;
    for (auto line : r.lines()) {
        ASSERT_EQ(line, "line " + std::to_string(n));
        ++n;
    }
    EXPECT_EQ(n, 5000);
    EXPECT_FALSE(r.last_error());
}

// A file held as an io::reader is closed through the handle, as a writer
// is (Go's ReadCloser); a buffered reader closes its source, as a buffered
// writer closes its writer; a stream with no close closes nothing
TEST_F(IoFile_Tests, AReaderHandleClosesItsStream) {
    ASSERT_TRUE(write_file(at("r"), "abc"));
    auto f = io::open(at("r"));
    ASSERT_TRUE(f);
    io::reader h(*f);
    EXPECT_TRUE(h.has_close());
    ASSERT_TRUE(h.close());
    EXPECT_TRUE(f->is_closed());
    byte b[1];
    auto after = h.read(b);
    ASSERT_FALSE(after);
    EXPECT_TRUE(after.error().is_closed());
    auto g = io::open(at("r"));
    ASSERT_TRUE(g);
    buffered_reader br(*g);
    ASSERT_EQ(value_of(br.read(b)), 1u);
    ASSERT_TRUE(br.close());
    EXPECT_TRUE(g->is_closed());
    io::reader none(make_tracked<buffer>(std::string_view("x")));
    EXPECT_FALSE(none.has_close());
    EXPECT_TRUE(none.close());
    EXPECT_THROW((void)io::reader().close(), std::logic_error);   // an empty value (DESIGN 781)
    auto k = io::open(at("r"));
    ASSERT_TRUE(k);
    io::reader hk(*k);
    EXPECT_TRUE(sgcl::async::spawn(hk.async_close()).wait());
    EXPECT_TRUE(k->is_closed());
    EXPECT_TRUE(sgcl::async::spawn(none.async_close()).wait());
    EXPECT_THROW((void)io::reader().async_close(), std::logic_error);
    io::writer sink([](span<const byte> d) { return d.size(); });
    EXPECT_FALSE(sink.has_close());
    EXPECT_TRUE(sgcl::async::spawn(sink.async_close()).wait());   // nothing to close: no pool
    auto tf = sgcl::async::spawn(async_temp_file(dir(), "t-*")).wait();
    ASSERT_TRUE(tf);
    EXPECT_TRUE(std::string_view(tf->path()).starts_with(_dir));
    (void)tf->close();
    auto td = sgcl::async::spawn(async_make_temp_dir(dir(), "d-*")).wait();
    ASSERT_TRUE(td);
    EXPECT_TRUE(is_directory(*td));
    sgcl::async::scheduler::stop();
}

TEST_F(IoFile_Tests, TempFileAndPipe) {
    auto t = temp_file(dir(), "up-*.tmp");
    ASSERT_TRUE(t) << t.error().message();
    auto name = path::base(t->path());
    EXPECT_TRUE(name.starts_with("up-"));
    EXPECT_TRUE(name.ends_with(".tmp"));
    EXPECT_EQ(name.size(), 3 + 10 + 4);
    EXPECT_TRUE(exists(t->path()));
    EXPECT_EQ(static_cast<unsigned>(value_of(t->stat()).mode), 0600u);
    ASSERT_TRUE(t->write("tmp"));
    ASSERT_TRUE(t->rewind());
    EXPECT_EQ(std::string_view(value_of(t->read_all_text())), "tmp");

    auto p = io::pipe();
    ASSERT_TRUE(p);
    auto& [rd, wr] = *p;
    EXPECT_EQ(p->read, rd);                                // the ends by name too
    EXPECT_EQ(p->write, wr);
    EXPECT_TRUE(rd.is_nonblocking());
    sgcl::root_ptr<file> held = sgcl::make_tracked<file>(wr);
    std::thread producer([w = held] {   // a thread's closure is unmanaged memory: a root_ptr to the handle
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
        w->write("through the pipe");
        w->close();
    });
    auto got = rd.read_all_text();   // the synchronous form polls on EAGAIN
    producer.join();
    ASSERT_TRUE(got);
    EXPECT_EQ(std::string_view(*got), "through the pipe");
}

namespace {
    std::string_view textof(std::span<const byte> b) {
        return std::string_view(reinterpret_cast<const char*>(b.data()), b.size());
    }

    task<void> delayed_ping(file wr);

    task<std::string> async_case(string file, std::string big) {
        // a regular file: through the blocking pool
        auto w = co_await async_write_file(file, string(big));
        if (!w) {
            co_return "write: " + w.error().message().str();
        }
        auto r = co_await async_read_file(file);
        if (!r || r->size() != big.size()) {
            co_return "read_file";
        }
        auto f = io::open(file);
        if (!f) {
            co_return "open";
        }
        vector<byte> held(6);   // an async read keeps its buffer: one with an owner (DESIGN 825)
        auto n = co_await f->async_read_full(held.as_slice());
        byte head[6];
        std::copy(held.begin(), held.end(), head);
        if (!n || *n != 6 || textof(head) != "qqqqqq") {
            co_return "read";
        }
        auto at5 = co_await f->async_read_at(held.as_slice(), big.size() - 3);
        if (!at5 || *at5 != 3) {
            co_return "read_at";
        }
        // a pipe: through the reactor, the reader waiting for the writer
        auto p = io::pipe();
        if (!p) {
            co_return "pipe";
        }
        auto [rd, wr] = *p;
        sgcl::async::go(delayed_ping(wr));
        auto got = co_await rd.async_read_all_text();
        if (!got) {
            co_return "pipe read: " + got.error().message().str();
        }
        co_return got->str();
    }

    task<void> delayed_ping(file wr) {
        co_await sgcl::async::sleep(std::chrono::milliseconds(5));
        co_await wr.async_write("ping");
        wr.close();
    }

    task<void> write_big(file wr, std::string big) {
        co_await wr.async_write(string(big));
        wr.close();
    }

    task<size_t> pipe_case(std::string big) {
        auto p = io::pipe();
        auto [rd, wr] = *p;
        auto writer = sgcl::async::spawn(write_big(wr, big));
        auto got = co_await rd.async_read_all();
        co_await writer;
        co_return got ? got->size() : 0;
    }
}

TEST_F(IoFile_Tests, AsyncOnThePoolAndTheReactor) {
    auto t = sgcl::async::spawn(async_case(at("async"), std::string(200000, 'q')));
    EXPECT_EQ(t.wait(), "ping");
    sgcl::async::scheduler::stop();
}

TEST_F(IoFile_Tests, PipeWriterBlocksUntilRead) {
    // more than the pipe's capacity: the writer waits for the reader
    auto t = sgcl::async::spawn(pipe_case(std::string(1 << 20, 'p')));
    EXPECT_EQ(t.wait(), size_t(1 << 20));
    sgcl::async::scheduler::stop();
}

// The async forms of the whole-file functions and read_dir, made from
// temporaries and started only after the full expression that made them:
// a task is lazy, so it must hold what it was given (a copy of the path
// and of the text), not a reference into the caller's frame. Under the
// address sanitizer a reference kept would be a use after its scope
TEST_F(IoFile_Tests, AsyncFormsHoldTheirArguments) {
    auto write = io::async_write_file(at(string("a")), string("written"));
    auto append = io::async_append_file(at(string("a")), string(" and more"));
    auto write_bytes = io::async_write_file(at(string("b")), as_bytes(string("bytes").as_slice()));
    auto append_bytes = io::async_append_file(at(string("b")), as_bytes(string("!").as_slice()));
    auto read_text = io::async_read_text(at(string("a")));
    auto read_bytes = io::async_read_file(at(string("b")));
    auto list = io::async_read_dir(string(dir()));
    EXPECT_TRUE(spawn(std::move(write)).wait());
    EXPECT_TRUE(spawn(std::move(append)).wait());
    EXPECT_TRUE(spawn(std::move(write_bytes)).wait());
    EXPECT_TRUE(spawn(std::move(append_bytes)).wait());
    auto text = spawn(std::move(read_text)).wait();
    ASSERT_TRUE(text);
    EXPECT_EQ(text->as_string_view(), "written and more");
    auto bytes = spawn(std::move(read_bytes)).wait();
    ASSERT_TRUE(bytes);
    EXPECT_EQ(as_text(std::span<const byte>(bytes->data(), bytes->size())), "bytes!");
    auto entries = spawn(std::move(list)).wait();
    ASSERT_TRUE(entries);
    EXPECT_EQ(entries->size(), 2u);
    sgcl::async::scheduler::stop();
}

// The async whole-file writes given text without an owner (a view of an
// array in a task's frame; a slice always has one, DESIGN 825): the pool's
// job may outlive the frame of a task let go of, so the text goes to it
// copied into a string. A FIFO holds the job in its open until the test
// reads it, after the task that gave the text has stopped waiting, changed
// it and ended
TEST_F(IoFile_Tests, AsyncWholeFileWritesCopyTextWithoutAnOwner) {
    for (bool append : {false, true}) {
        string fifo = at(append ? "append" : "write");
        ASSERT_EQ(::mkfifo(fifo.c_str(), 0600), 0);
        auto run = [fifo, append]() -> task<bool> {
            std::array<char, 64> plain;   // in the frame: no owner
            plain.fill('a');
            const std::string_view data(plain.data(), plain.size());
            auto t = append ? io::async_append_file(fifo, data) : io::async_write_file(fifo, data);
            auto r = co_await with_timeout(std::move(t), std::chrono::milliseconds(20));
            plain.fill('b');
            co_return !r;   // timed out: the job waits in the open of the FIFO
        };
        ASSERT_TRUE(spawn(run()).wait());
        auto got = io::read_file(fifo);   // the reading end: the job's open goes on
        ASSERT_TRUE(got);
        EXPECT_EQ(as_text(std::span<const byte>(got->data(), got->size())), std::string(64, 'a')) << (append ? "append_file" : "write_file");
    }
    sgcl::async::scheduler::stop();
}

namespace {
    // A FIFO's file shared with the thread that opens or uses it (a handle
    // lives in a managed object, which a thread's closure holds by a root)
    struct FifoEnd {
        io::file f;
    };

    // Whether the reactor's slot of `fd` holds a parked wait of `dir` (0 a
    // read, 1 a write): what the old code did before it waited for good
    bool parked_on_reactor(int fd, int dir) {
        auto* s = sgcl::async::detail::reactor_instance().find(fd);
        return s && (s->state[dir].load() & sgcl::async::detail::PollSlot::Parked);
    }

    // Up to `most` for the end at `fd` to be in its wait: seen on the
    // reactor (the old code), else in its call, where nothing shows (the
    // time alone)
    void until_waiting(int fd, int dir, std::chrono::milliseconds most) {
        const auto until = std::chrono::steady_clock::now() + most;
        while (!parked_on_reactor(fd, dir) && std::chrono::steady_clock::now() < until) {
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
    }

    // Up to `net` for `flag`: a net (RULES, tests under load), not a measure
    bool set_within(const std::atomic<int>& flag, std::chrono::seconds net) {
        const auto until = std::chrono::steady_clock::now() + net;
        while (!flag.load() && std::chrono::steady_clock::now() < until) {
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        return flag.load() != 0;
    }

    // The FIFO's reading end as io::open makes it, and the writer's end,
    // made here with open(2), with no open that waits: a reader of its own
    // first (non-blocking), then the writer (non-blocking, a reader there),
    // then io::open's reader (a writer there), the first reader closed, the
    // writer made blocking. -1 when one of them fails, nothing left open
    int open_both(const string& fifo, const sgcl::root_ptr<FifoEnd>& end) {
        const int keeper = ::open(fifo.c_str(), O_RDONLY | O_NONBLOCK | O_CLOEXEC);
        if (keeper < 0) {
            return -1;
        }
        const int w = ::open(fifo.c_str(), O_WRONLY | O_NONBLOCK | O_CLOEXEC);
        auto f = w >= 0 ? io::open(fifo, open_flags::read) : expected<io::file, io::error>(io::file());
        ::close(keeper);
        if (w < 0 || !f || !*f || ::fcntl(w, F_SETFL, ::fcntl(w, F_GETFL) & ~O_NONBLOCK) != 0) {
            if (w >= 0) {
                ::close(w);
            }
            if (f && *f) {
                (void)f->close();
            }
            return -1;
        }
        end->f = *f;
        return w;
    }

    // What a test of a FIFO left waiting when the code under test missed an
    // event, ended through the FIFO's other end, so that a defect fails the
    // test instead of hanging it: a writer waiting for room drained by a
    // reader of its own until `written` (a net of 30 s), a read waiting in
    // its call given a byte and then the end of file (a writer of its own,
    // closed), a wait on the reactor (the old code) ended by the close
    void unstick(const string& fifo, const FifoEnd& end, const std::atomic<int>* written) {
        if (written) {
            const int r = ::open(fifo.c_str(), O_RDONLY | O_NONBLOCK | O_CLOEXEC);
            const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(30);
            char b[65536];
            while (r >= 0 && !written->load() && std::chrono::steady_clock::now() < until) {
                if (::read(r, b, sizeof b) <= 0) {
                    std::this_thread::sleep_for(std::chrono::milliseconds(1));
                }
            }
            if (r >= 0) {
                ::close(r);
            }
        }
        const int w = ::open(fifo.c_str(), O_WRONLY | O_NONBLOCK | O_CLOEXEC);
        if (w >= 0) {
            (void)!::write(w, "u", 1);
            ::close(w);
        }
        (void)end.f.close();
    }

    sgcl::async::task<expected<size_t, io::error>> read_twice(io::file f, std::atomic<int>* first, std::atomic<int>* done) {
        sgcl::vector<byte> b(16);
        auto n = co_await f.async_read(b.as_slice());
        first->store(n && *n == 1 ? 1 : -1);
        auto r = co_await f.async_read(b.as_slice());   // after the data: the end of file
        done->store(1);
        co_return r;
    }

    sgcl::async::task<size_t> read_once(io::file f) {
        sgcl::vector<byte> b(16);
        auto n = co_await f.async_read(b.as_slice());
        co_return n ? *n : 0;
    }

    sgcl::async::task<size_t> read_to_end(io::file f, std::atomic<size_t>* got, std::atomic<int>* done) {
        sgcl::vector<byte> b(65536);
        for (;;) {
            auto n = co_await f.async_read(b.as_slice());
            if (!n || *n == 0) {
                break;
            }
            got->fetch_add(*n);
        }
        done->store(1);
        co_return got->load();
    }
}

// fix-io-load-failures (DESIGN 911): macOS's kqueue tells neither end of a
// FIFO that the other went away: no EV_EOF on the reader's EVFILT_READ when
// the last writer closes, none on the writer's EVFILT_WRITE when the last
// reader does (a pipe(2) has both; the read itself answers 0, the write
// EPIPE). io::open made a FIFO non-blocking and waited for it on the
// reactor, so a reader that had read the data before the writer closed
// waited for good: AsyncWholeFileWritesCopyTextWithoutAnOwner hung 10 min
// in the integration run of 2026-10-31 (read_file's wait after the 64
// bytes, the pool's job done and its end closed; reproduced beside a load:
// the reader's slot parked, read(2) answering 0, a fresh kqueue reporting
// nothing). On macOS a FIFO stays blocking, its calls parked in the call:
// the end of file and EPIPE come from the calls. Each case lets the end
// that waits get into its wait before the other end goes (on the old code
// its parked slot is seen first; else 200 ms): a thread's read, a task's
// read, a thread's write. Fails on the old code (70b92ccb4): both reads get
// no end of file, their waits ended by the test's close after the net (the
// write, which the same kqueue does not wake either in a probe of plain
// calls, answered EPIPE there too: it checks the blocking write's EPIPE)
TEST_F(IoFile_Tests, AFifosOtherEndGoneEndsTheWait) {
    using namespace std::chrono_literals;
    {
        // a thread's read
        string fifo = at("read");
        ASSERT_EQ(::mkfifo(fifo.c_str(), 0600), 0);
        sgcl::root_ptr<FifoEnd> end = sgcl::make_tracked<FifoEnd>();
        const int w = open_both(fifo, end);
        ASSERT_GE(w, 0);
        std::atomic<int> first = 0;
        std::atomic<int> done = 0;
        std::atomic<long> got = -1;
        std::thread th([&first, &done, &got, end] {
            char b[16];
            auto n = end->f.read(span<byte>(reinterpret_cast<byte*>(b), sizeof b));
            first = n && *n == 1 ? 1 : -1;
            auto r = end->f.read(span<byte>(reinterpret_cast<byte*>(b), sizeof b));   // after the data: the end of file
            got = r ? long(*r) : -long(r.error().code().value());
            done = 1;
        });
        EXPECT_EQ(::write(w, "x", 1), 1);
        EXPECT_TRUE(set_within(first, 30s));
        until_waiting(end->f.fd(), 0, 200ms);
        ::close(w);
        const bool ended = set_within(done, 30s);
        if (!ended) {
            unstick(fifo, *end, nullptr);   // a defect fails the test, never hangs it
        }
        th.join();
        EXPECT_TRUE(ended) << "a thread's read: no end of file";
        EXPECT_EQ(first.load(), 1);
        EXPECT_EQ(got.load(), 0);
        (void)end->f.close();
    }
    {
        // a task's read
        string fifo = at("task");
        ASSERT_EQ(::mkfifo(fifo.c_str(), 0600), 0);
        sgcl::root_ptr<FifoEnd> end = sgcl::make_tracked<FifoEnd>();
        const int w = open_both(fifo, end);
        ASSERT_GE(w, 0);
        std::atomic<int> first = 0;
        std::atomic<int> done = 0;
        auto t = spawn(read_twice(end->f, &first, &done));
        EXPECT_EQ(::write(w, "x", 1), 1);
        EXPECT_TRUE(set_within(first, 30s));
        until_waiting(end->f.fd(), 0, 200ms);
        ::close(w);
        const bool ended = set_within(done, 30s);
        if (!ended) {
            unstick(fifo, *end, nullptr);
        }
        auto r = t.wait();
        EXPECT_TRUE(ended) << "a task's read: no end of file";
        EXPECT_EQ(first.load(), 1);
        ASSERT_TRUE(r) << r.error().message();
        EXPECT_EQ(*r, 0u);
        (void)end->f.close();
    }
    {
        // a thread's write that waits for room
        string fifo = at("write");
        ASSERT_EQ(::mkfifo(fifo.c_str(), 0600), 0);
        const int reader = ::open(fifo.c_str(), O_RDONLY | O_NONBLOCK | O_CLOEXEC);   // so that the writer's open does not wait
        ASSERT_GE(reader, 0);
        sgcl::root_ptr<FifoEnd> end = sgcl::make_tracked<FifoEnd>();
        auto opened = io::open(fifo, open_flags::write);
        ASSERT_TRUE(opened);
        end->f = *opened;
        std::atomic<int> done = 0;
        std::atomic<int> code = 0;
        std::thread th([&done, &code, end] {
            const std::string big(1 << 20, 'w');   // past what the FIFO holds: the write waits for room
            auto r = end->f.write(span<const byte>(reinterpret_cast<const byte*>(big.data()), big.size()));
            code = r ? 0 : r.error().code().value();
            done = 1;
        });
        until_waiting(end->f.fd(), 1, 200ms);
        ::close(reader);
        const bool ended = set_within(done, 30s);
        if (!ended) {
            unstick(fifo, *end, &done);
        }
        th.join();
        EXPECT_TRUE(ended) << "a thread's write: no EPIPE";
        EXPECT_EQ(code.load(), EPIPE);
        (void)end->f.close();
    }
    sgcl::async::scheduler::stop();
}

// fix-io-load-failures fix round 1 (DESIGN 911, review D2): a task's read of
// a FIFO whose writer stays open and silent holds a thread of the blocking
// pool inside read(2), which close() does not end; the end of the program
// does not wait for it (the pool's stop lets a thread in such a call go,
// blocking.cpp: BlockingPool::stop). In a child of its own (gtest's
// threadsafe death test), which ends the program (std::exit, as a return
// from main does) with the task's read in its call: once as it is, once
// after the file's close(), in its parent's temp root (tests/common/
// temp_dir.h), which the parent removes. A net of 30 s (alarm: a hang is
// killed by SIGALRM and fails the test). Fails on 045681931 (the first fix:
// the stop waited for the thread for good; each case killed at 30 s)
namespace io_file_exit {
    // gtest's EXPECT_EXIT names the C stream stderr, which `using namespace
    // sgcl::io` above makes ambiguous with io::stderr (sgcl/io/os.h)
    using ::stderr;

    TEST_F(IoFile_Tests, TheProgramsEndDoesNotWaitForAFifosRead) {
        GTEST_FLAG_SET(death_test_style, "threadsafe");
        for (const bool closed : {false, true}) {
            SCOPED_TRACE(closed ? "closed first" : "as it is");
            string fifo = at(closed ? "exit-closed" : "exit");
            ASSERT_EQ(::mkfifo(fifo.c_str(), 0600), 0);
            EXPECT_EXIT(
                {
                    ::alarm(30);
                    sgcl::root_ptr<FifoEnd> end = sgcl::make_tracked<FifoEnd>();
                    const int w = open_both(fifo, end);
                    if (w < 0) {
                        std::_Exit(2);
                    }
                    auto t = spawn(read_once(end->f));
                    // the job taken by a thread of the pool, its read made or about to be
                    const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(20);
                    for (;;) {
                        const auto st = sgcl::async::blocking_pool::get_statistics();
                        if ((st.threads > st.idle && st.queued == 0) || std::chrono::steady_clock::now() > until) {
                            break;
                        }
                        std::this_thread::sleep_for(std::chrono::milliseconds(1));
                    }
                    std::this_thread::sleep_for(std::chrono::milliseconds(50));   // into the call, most likely: the stop takes either case
                    if (closed) {
                        (void)end->f.close();
                    }
                    std::exit(0);   // the writer `w` open and silent: the read never ends
                },
                testing::ExitedWithCode(0), "");
        }
    }

    // The writer of the late write below (a plain number: an atexit
    // handler's, read after the runtime's statics are gone)
    int late_writer = -1;

    // Runs after the blocking pool's destruction (registered before the
    // pool is first used): the runtime has ended (else exit 3), the byte
    // written makes the read the pool's stop let go of return, and the wait
    // lets its thread reach what follows the call
    void late_write() {
        if (!sgcl::async::detail::runtime_exiting()) {
            std::_Exit(3);
        }
        (void)!::write(late_writer, "y", 1);
        std::this_thread::sleep_for(std::chrono::milliseconds(300));
    }

    // fix-io-load-failures fix round 2 (DESIGN 911, re-review R1): a call the
    // pool's stop let go of that returns before the process is gone — its
    // writer writes from an atexit handler that runs after the pool's
    // destruction — holds its thread touching nothing more: the program
    // still ends with 0. Fails on 715e83d88 in a build with assertions (the
    // hold parked again inside the caller's park: park_call's assertion "a
    // block inside a block", exit 134); a net of 30 s as above
    TEST_F(IoFile_Tests, ACallReturningAfterTheProgramsEndTouchesNothing) {
        GTEST_FLAG_SET(death_test_style, "threadsafe");
        string fifo = at("exit-late");
        ASSERT_EQ(::mkfifo(fifo.c_str(), 0600), 0);
        EXPECT_EXIT(
            {
                ::alarm(30);
                std::atexit(late_write);   // before the pool's first use: run after its destruction
                sgcl::root_ptr<FifoEnd> end = sgcl::make_tracked<FifoEnd>();
                late_writer = open_both(fifo, end);
                if (late_writer < 0) {
                    std::_Exit(2);
                }
                auto t = spawn(read_once(end->f));
                const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(20);
                for (;;) {
                    const auto st = sgcl::async::blocking_pool::get_statistics();
                    if ((st.threads > st.idle && st.queued == 0) || std::chrono::steady_clock::now() > until) {
                        break;
                    }
                    std::this_thread::sleep_for(std::chrono::milliseconds(1));
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(50));
                std::exit(0);
            },
            testing::ExitedWithCode(0), "");
    }

    // fix-io-fd round 1 (DESIGN 922, review D1): a standard stream over a
    // FIFO the program made non-blocking is served as from_fd serves one
    // (src/io/file.cpp: std_stream through served_as_given): on macOS off
    // the reactor, whose kqueue misses the FIFO's end of file and its
    // reader's close. io::stdin and io::stdout are made once a process, at
    // their first use, so each case runs in a child of its own (gtest's
    // threadsafe death test), which puts the FIFO's end on descriptor 0 or 1
    // before that use: io::stdin reads the byte written from the blocking
    // other end and then the end of file once that end is closed (100 ms
    // later, the read waiting meanwhile); io::stdout's write of 1 MB, past
    // what the FIFO holds, ends in EPIPE when the reader closes (SIGPIPE
    // ignored: the standard streams do not hold it back). A net of 30 s
    // (alarm: a hang is killed by SIGALRM and fails the test). Exit 3: the
    // stream on the reactor on macOS, looked at after the wait; 4 and 5: a
    // wrong result. Fails on 50add1a81: both children killed by the alarm
    TEST_F(IoFile_Tests, AStandardStreamOverANonBlockingFifoEndsItsWait) {
        GTEST_FLAG_SET(death_test_style, "threadsafe");
        for (const bool reading : {true, false}) {
            SCOPED_TRACE(reading ? "io::stdin" : "io::stdout");
            string fifo = at(reading ? "std-in" : "std-out");
            ASSERT_EQ(::mkfifo(fifo.c_str(), 0600), 0);
            EXPECT_EXIT(
                {
                    ::alarm(30);
                    const int r = ::open(fifo.c_str(), O_RDONLY | O_NONBLOCK | O_CLOEXEC);
                    const int w = ::open(fifo.c_str(), (reading ? O_WRONLY : O_WRONLY | O_NONBLOCK) | O_CLOEXEC);   // a reader there: no open waits
                    if (r < 0 || w < 0) {
                        std::_Exit(2);
                    }
                    const int given = reading ? r : w;
                    const int other = reading ? w : r;
                    if (::dup2(given, reading ? 0 : 1) < 0) {
                        std::_Exit(2);
                    }
                    ::close(given);
                    io::file f = reading ? io::stdin.file() : io::stdout.file();   // the stream's first use
#if defined(__APPLE__)
                    const int reactor = f.is_nonblocking() ? 3 : 0;   // looked at after the wait, which shows the hang
#else
                    (void)f;
                    const int reactor = 0;
#endif
                    if (reading) {
                        if (::write(other, "x", 1) != 1) {
                            std::_Exit(2);
                        }
                        std::thread closer([other] {
                            std::this_thread::sleep_for(std::chrono::milliseconds(100));
                            ::close(other);   // the writer gone while the second read waits
                        });
                        char b[16];
                        auto n = io::stdin.read(span<byte>(reinterpret_cast<byte*>(b), sizeof b));
                        auto end = io::stdin.read(span<byte>(reinterpret_cast<byte*>(b), sizeof b));
                        closer.join();
                        std::_Exit(n && *n == 1 && b[0] == 'x' && end && *end == 0 ? reactor : 4);
                    }
                    ::signal(SIGPIPE, SIG_IGN);
                    std::thread closer([other] {
                        std::this_thread::sleep_for(std::chrono::milliseconds(100));
                        ::close(other);   // the reader gone while the write waits for room
                    });
                    const std::string big(1 << 20, 'w');
                    auto written = io::stdout.write(span<const byte>(reinterpret_cast<const byte*>(big.data()), big.size()));
                    closer.join();
                    std::_Exit(!written && written.error().code().value() == EPIPE ? reactor : 5);
                },
                testing::ExitedWithCode(0), "");
        }
    }
}

// fix-io-load-failures (DESIGN 911): the same kqueue misses a FIFO's data in
// mid-stream too: a probe of plain calls (a non-blocking reader with an
// EV_CLEAR EVFILT_READ, a writer of 64 KB blocks) saw 164 waits of 2 s with
// 8 KB in the FIFO and no event in its first 1.5 MB, where a pipe(2) missed
// none in 5 × 64 MB. On the reactor, which waits for the event alone, the
// reader waited for good while the writer waited for room. 32 MB through a
// FIFO, read by a thread and by a task to the end of file. Fails on the old
// code (70b92ccb4): the thread stopped after 16 KB, the task after 32 KB,
// their waits ended by the test's close after the net
TEST_F(IoFile_Tests, AFifoStreamsToItsEnd) {
    using namespace std::chrono_literals;
    constexpr size_t Total = size_t(32) << 20;
    for (const bool task : {false, true}) {
        SCOPED_TRACE(task ? "a task's read" : "a thread's read");
        string fifo = at(task ? "stream-task" : "stream");
        ASSERT_EQ(::mkfifo(fifo.c_str(), 0600), 0);
        sgcl::root_ptr<FifoEnd> end = sgcl::make_tracked<FifoEnd>();
        const int w = open_both(fifo, end);
        ASSERT_GE(w, 0);
#if defined(F_SETNOSIGPIPE)
        ASSERT_EQ(::fcntl(w, F_SETNOSIGPIPE, 1), 0);   // the old code's stalled writer gets EPIPE when the test closes the reader
#endif
        std::atomic<int> wrote = 0;
        std::thread writer([w, &wrote] {
            const std::string block(65536, 'w');
            size_t left = Total;
            while (left) {
                const ssize_t n = ::write(w, block.data(), left < block.size() ? left : block.size());
                if (n <= 0) {
                    break;
                }
                left -= size_t(n);
            }
            ::close(w);
            wrote = left == 0 ? 1 : -1;
        });
        std::atomic<size_t> got = 0;
        std::atomic<int> done = 0;
        if (!task) {
            std::thread reader([&got, &done, end] {
                std::string b(65536, '\0');
                for (;;) {
                    auto n = end->f.read(span<byte>(reinterpret_cast<byte*>(b.data()), b.size()));
                    if (!n || *n == 0) {
                        break;
                    }
                    got.fetch_add(*n);
                }
                done = 1;
            });
            const bool ended = set_within(done, 30s);
            if (!ended) {
                unstick(fifo, *end, &wrote);   // a defect fails the test, never hangs it
            }
            reader.join();
            EXPECT_TRUE(ended) << "stopped after " << got.load() << " bytes";
        } else {
            auto t = spawn(read_to_end(end->f, &got, &done));
            const bool ended = set_within(done, 30s);
            if (!ended) {
                unstick(fifo, *end, &wrote);
            }
            (void)t.wait();
            EXPECT_TRUE(ended) << "stopped after " << got.load() << " bytes";
        }
        writer.join();
        EXPECT_EQ(got.load(), Total);
        EXPECT_EQ(wrote.load(), 1);
        (void)end->f.close();
    }
    sgcl::async::scheduler::stop();
}

namespace {
    // A FIFO's end made non-blocking by the program, given to from_fd
    // (fix-io-fd, DESIGN 922), and the other end, a plain descriptor of the
    // test's (blocking): no open waits, a reader being there first. -1 when
    // one of them fails, nothing left open
    int open_given(const string& fifo, const sgcl::root_ptr<FifoEnd>& end, bool reader) {
        const int r = ::open(fifo.c_str(), O_RDONLY | O_NONBLOCK | O_CLOEXEC);
        if (r < 0) {
            return -1;
        }
        const int w = ::open(fifo.c_str(), O_WRONLY | O_NONBLOCK | O_CLOEXEC);
        if (w < 0) {
            ::close(r);
            return -1;
        }
        const int given = reader ? r : w;
        const int other = reader ? w : r;
        if (::fcntl(other, F_SETFL, ::fcntl(other, F_GETFL) & ~O_NONBLOCK) != 0) {
            ::close(r);
            ::close(w);
            return -1;
        }
        end->f = io::from_fd(given, fifo);
        return other;
    }

    sgcl::async::task<expected<size_t, io::error>> read_marking(io::file f, std::atomic<int>* done) {
        sgcl::vector<byte> b(16);
        auto r = co_await f.async_read(b.as_slice());
        done->store(1);
        co_return r;
    }

    sgcl::async::task<int> write_past_room(io::file f, std::atomic<int>* done) {
        sgcl::vector<byte> big(size_t(1) << 20);   // past what the FIFO holds: the write waits for room
        auto r = co_await f.async_write(big.as_slice());
        done->store(1);
        co_return r ? 0 : r.error().code().value();
    }
}

// fix-io-fd (DESIGN 922): io::from_fd of a FIFO the program made
// non-blocking waited on the reactor, where macOS's kqueue misses a FIFO's
// end of file and its other end's close (DESIGN 911; a probe of plain calls
// on macOS 26.5.2: kqueue and poll(2) saw none of 800 such ends, select(2)
// all of them), so its read after the data, or its write waiting for room,
// waited for good. Now on macOS the file is served as io::open's FIFO is, in
// its calls and by the pool, the program's O_NONBLOCK kept and the EAGAIN
// waited for in the call (select(2), at most 100 ms between tries). A
// thread's read and a task's read to the end of file, a thread's write and
// a task's write to the reader's close (EPIPE), each end let into its wait
// before the other goes (on the old code its parked slot on the reactor is
// seen first; else 200 ms); the flag stays the program's. Fails on the old
// code (50add1a81): the reads get no end of file and the writes no EPIPE,
// their waits ended by the test's close after the net of 30 s
TEST_F(IoFile_Tests, AGivenNonBlockingFifoEndsItsWaits) {
    using namespace std::chrono_literals;
    for (const bool task : {false, true}) {
        SCOPED_TRACE(task ? "a task's read" : "a thread's read");
        string fifo = at(task ? "given-task" : "given-read");
        ASSERT_EQ(::mkfifo(fifo.c_str(), 0600), 0);
        sgcl::root_ptr<FifoEnd> end = sgcl::make_tracked<FifoEnd>();
        const int w = open_given(fifo, end, true);
        ASSERT_GE(w, 0);
        const int flags = ::fcntl(end->f.fd(), F_GETFL);
        EXPECT_TRUE(flags >= 0 && (flags & O_NONBLOCK)) << "the program's flag changed";
#if defined(__APPLE__)
        EXPECT_FALSE(end->f.is_nonblocking()) << "on macOS a FIFO is not the reactor's";
#else
        EXPECT_TRUE(end->f.is_nonblocking());
#endif
        std::atomic<int> first = 0;
        std::atomic<int> done = 0;
        std::atomic<long> got = -1;
        sgcl::async::task<expected<size_t, io::error>> t;
        std::thread th;
        if (task) {
            t = spawn(read_twice(end->f, &first, &done));
        } else {
            th = std::thread([&first, &done, &got, end] {
                char b[16];
                auto n = end->f.read(span<byte>(reinterpret_cast<byte*>(b), sizeof b));
                first = n && *n == 1 ? 1 : -1;
                auto r = end->f.read(span<byte>(reinterpret_cast<byte*>(b), sizeof b));   // after the data: the end of file
                got = r ? long(*r) : -long(r.error().code().value());
                done = 1;
            });
        }
        EXPECT_EQ(::write(w, "x", 1), 1);
        EXPECT_TRUE(set_within(first, 30s));
        until_waiting(end->f.fd(), 0, 200ms);
        ::close(w);
        const bool ended = set_within(done, 30s);
        if (!ended) {
            unstick(fifo, *end, nullptr);   // a defect fails the test, never hangs it
        }
        if (task) {
            auto r = t.wait();
            got = r ? long(*r) : -long(r.error().code().value());
        } else {
            th.join();
        }
        EXPECT_TRUE(ended) << "no end of file";
        EXPECT_EQ(first.load(), 1);
        EXPECT_EQ(got.load(), 0);
        (void)end->f.close();
    }
    for (const bool task : {false, true}) {
        SCOPED_TRACE(task ? "a task's write" : "a thread's write");
        string fifo = at(task ? "given-task-write" : "given-write");
        ASSERT_EQ(::mkfifo(fifo.c_str(), 0600), 0);
        sgcl::root_ptr<FifoEnd> end = sgcl::make_tracked<FifoEnd>();
        const int reader = open_given(fifo, end, false);
        ASSERT_GE(reader, 0);
        std::atomic<int> done = 0;
        std::atomic<int> code = 0;
        sgcl::async::task<int> t;
        std::thread th;
        if (task) {
            t = spawn(write_past_room(end->f, &done));
        } else {
            th = std::thread([&done, &code, end] {
                const std::string big(1 << 20, 'w');   // past what the FIFO holds: the write waits for room
                auto r = end->f.write(span<const byte>(reinterpret_cast<const byte*>(big.data()), big.size()));
                code = r ? 0 : r.error().code().value();
                done = 1;
            });
        }
        until_waiting(end->f.fd(), 1, 200ms);
        ::close(reader);
        const bool ended = set_within(done, 30s);
        if (!ended) {
            unstick(fifo, *end, &done);
        }
        if (task) {
            code = t.wait();
        } else {
            th.join();
        }
        EXPECT_TRUE(ended) << "no EPIPE";
        EXPECT_EQ(code.load(), EPIPE);
        (void)end->f.close();
    }
    sgcl::async::scheduler::stop();
}

// fix-io-fd (DESIGN 922): the wait of a given non-blocking FIFO numbered
// past FD_SETSIZE (1024; a descriptor set of its own size, which select(2)
// takes under _DARWIN_UNLIMITED_SELECT on macOS): a thread's read after the
// data still sees the end of file. The descriptor is moved to 3000 or above
// (the runtime raises the process's limit of open files)
TEST_F(IoFile_Tests, AGivenNonBlockingFifoPastTheSetSizeEndsItsWait) {
    using namespace std::chrono_literals;
    string fifo = at("given-high");
    ASSERT_EQ(::mkfifo(fifo.c_str(), 0600), 0);
    const int low = ::open(fifo.c_str(), O_RDONLY | O_NONBLOCK | O_CLOEXEC);
    ASSERT_GE(low, 0);
    const int r = ::fcntl(low, F_DUPFD_CLOEXEC, 3000);
    ::close(low);
    ASSERT_GE(r, 3000) << "the limit of open files: " << errno;
    const int w = ::open(fifo.c_str(), O_WRONLY | O_CLOEXEC);
    ASSERT_GE(w, 0);
    sgcl::root_ptr<FifoEnd> end = sgcl::make_tracked<FifoEnd>();
    end->f = io::from_fd(r, fifo);
    std::atomic<int> first = 0;
    std::atomic<int> done = 0;
    std::atomic<long> got = -1;
    std::thread th([&first, &done, &got, end] {
        char b[16];
        auto n = end->f.read(span<byte>(reinterpret_cast<byte*>(b), sizeof b));
        first = n && *n == 1 ? 1 : -1;
        auto again = end->f.read(span<byte>(reinterpret_cast<byte*>(b), sizeof b));
        got = again ? long(*again) : -long(again.error().code().value());
        done = 1;
    });
    EXPECT_EQ(::write(w, "x", 1), 1);
    EXPECT_TRUE(set_within(first, 30s));
    until_waiting(end->f.fd(), 0, 200ms);
    ::close(w);
    const bool ended = set_within(done, 30s);
    if (!ended) {
        unstick(fifo, *end, nullptr);
    }
    th.join();
    EXPECT_TRUE(ended) << "no end of file";
    EXPECT_EQ(first.load(), 1);
    EXPECT_EQ(got.load(), 0);
    (void)end->f.close();
}

// fix-io-fd (DESIGN 922): 32 MB through a FIFO the program made
// non-blocking, read by a thread and by a task to the end of file: the
// EAGAIN of every empty moment waited for in the call, never a wait that
// misses the data or the end
TEST_F(IoFile_Tests, AGivenNonBlockingFifoStreamsToItsEnd) {
    using namespace std::chrono_literals;
    constexpr size_t Total = size_t(32) << 20;
    for (const bool task : {false, true}) {
        SCOPED_TRACE(task ? "a task's read" : "a thread's read");
        string fifo = at(task ? "given-stream-task" : "given-stream");
        ASSERT_EQ(::mkfifo(fifo.c_str(), 0600), 0);
        sgcl::root_ptr<FifoEnd> end = sgcl::make_tracked<FifoEnd>();
        const int w = open_given(fifo, end, true);
        ASSERT_GE(w, 0);
#if defined(F_SETNOSIGPIPE)
        ASSERT_EQ(::fcntl(w, F_SETNOSIGPIPE, 1), 0);   // a stalled writer gets EPIPE when the test closes the reader
#endif
        std::atomic<int> wrote = 0;
        std::thread writer([w, &wrote] {
            const std::string block(65536, 'w');
            size_t left = Total;
            while (left) {
                const ssize_t n = ::write(w, block.data(), left < block.size() ? left : block.size());
                if (n <= 0) {
                    break;
                }
                left -= size_t(n);
            }
            ::close(w);
            wrote = left == 0 ? 1 : -1;
        });
        std::atomic<size_t> got = 0;
        std::atomic<int> done = 0;
        if (!task) {
            std::thread reader([&got, &done, end] {
                std::string b(65536, '\0');
                for (;;) {
                    auto n = end->f.read(span<byte>(reinterpret_cast<byte*>(b.data()), b.size()));
                    if (!n || *n == 0) {
                        break;
                    }
                    got.fetch_add(*n);
                }
                done = 1;
            });
            const bool ended = set_within(done, 30s);
            if (!ended) {
                unstick(fifo, *end, &wrote);
            }
            reader.join();
            EXPECT_TRUE(ended) << "stopped after " << got.load() << " bytes";
        } else {
            auto t = spawn(read_to_end(end->f, &got, &done));
            const bool ended = set_within(done, 30s);
            if (!ended) {
                unstick(fifo, *end, &wrote);
            }
            (void)t.wait();
            EXPECT_TRUE(ended) << "stopped after " << got.load() << " bytes";
        }
        writer.join();
        EXPECT_EQ(got.load(), Total);
        EXPECT_EQ(wrote.load(), 1);
        (void)end->f.close();
    }
    sgcl::async::scheduler::stop();
}

// fix-io-fd (DESIGN 922): the wait in the call of a FIFO from_fd took
// non-blocking ends at a close() from another thread (errc::closed), as a
// wait on the reactor does, within the bound between its tries (100 ms):
// a thread's read and a task's read of a FIFO whose writer stays open and
// silent. The net of 30 s fails the test, never hangs it
TEST_F(IoFile_Tests, ACloseEndsTheWaitOfAGivenNonBlockingFifo) {
    using namespace std::chrono_literals;
    for (const bool task : {false, true}) {
        SCOPED_TRACE(task ? "a task's read" : "a thread's read");
        string fifo = at(task ? "given-close-task" : "given-close");
        ASSERT_EQ(::mkfifo(fifo.c_str(), 0600), 0);
        sgcl::root_ptr<FifoEnd> end = sgcl::make_tracked<FifoEnd>();
        const int w = open_given(fifo, end, true);
        ASSERT_GE(w, 0);
        std::atomic<int> done = 0;
        std::atomic<int> code = 0;
        std::thread th;
        sgcl::async::task<expected<size_t, io::error>> t;
        if (task) {
            t = spawn(read_marking(end->f, &done));
        } else {
            th = std::thread([&done, &code, end] {
                char b[16];
                auto r = end->f.read(span<byte>(reinterpret_cast<byte*>(b), sizeof b));
                code = r ? -1 : (r.error().code() == io::errc::closed ? 1 : -2);
                done = 1;
            });
        }
        until_waiting(end->f.fd(), 0, 200ms);
        EXPECT_FALSE(done.load()) << "a read of a silent writer returned";
        (void)end->f.close();
        const bool ended = set_within(done, 30s);
        if (!ended) {
            (void)!::write(w, "u", 1);   // a defect fails the test, never hangs it
        }
        if (task) {
            auto r = t.wait();
            EXPECT_FALSE(r);
            if (!r) {
                EXPECT_TRUE(r.error().code() == io::errc::closed) << r.error().message();
            }
        } else {
            th.join();
            EXPECT_EQ(code.load(), 1);
        }
        EXPECT_TRUE(ended) << "the close did not end the wait";
        ::close(w);
    }
    sgcl::async::scheduler::stop();
}

// The async whole-file writes of a text hold a slice that has an owner as it
// is and copy any other text into a string (DESIGN 642): four tasks made of
// a 512 KB piece of a string allocate their frames only, four made of a
// std::string of 512 KB a copy each (2 MB). The tasks are made and dropped
// unstarted; one of each is then run and read back
TEST_F(IoFile_Tests, AsyncTextWritesHoldAnOwnedSliceAndCopyTheRest) {
    const size_t n = 512 * 1024;
    string big(std::string(n + 2, 'q'));
    string_slice piece = big.as_slice(1, n);
    std::string plain(n, 'p');
    string target = at("text");
    const size_t owned = managed_bytes_of(4, [&] {
        auto w = io::async_write_file(target, piece);
        auto a = io::async_append_file(target, piece);
    });
    const size_t copied = managed_bytes_of(4, [&] {
        auto w = io::async_write_file(target, plain);
    });
    EXPECT_LT(owned, 256u * 1024) << "an owned slice copied";
    EXPECT_GE(copied, 4 * n) << "a std::string not copied";
    ASSERT_TRUE(spawn(io::async_write_file(target, piece)).wait());
    ASSERT_TRUE(spawn(io::async_append_file(target, plain)).wait());
    auto back = io::read_file(target);
    ASSERT_TRUE(back);
    EXPECT_EQ(back->size(), 2 * n);
    EXPECT_EQ(as_text(std::span<const byte>(back->data(), n)), std::string(n, 'q'));
    sgcl::async::scheduler::stop();
}

// The async whole-file writes of a text without an owner past a string's
// max_size() (UINT32_MAX characters): the text is copied into a managed block
// of bytes, which has no such limit, never into a string, whose constructor
// throws length_error there (review of 828, finding 1). The text is a
// std::string_view of UINT32_MAX + 1 bytes over anonymous pages never
// written (no memory until the copy reads them, then 4 GiB of zero pages);
// each copy is 4 GiB of managed memory, collected before the next. The three
// forms are made and dropped unstarted: the copy is made with the task, where
// the string threw. None is run, each would write 4 GiB to the disk; a write
// of more than one call's most (INT_MAX bytes on macOS) is
// AWholeFilePastIntMaxWrittenAndReadBack's (DESIGN 840)
TEST_F(IoFile_Tests, AsyncTextWritesPastFourGiBCopyIntoBytes) {
    const size_t n = size_t(UINT32_MAX) + 1;
    void* pages = ::mmap(nullptr, n, PROT_READ, MAP_PRIVATE | MAP_ANON, -1, 0);
    if (pages == MAP_FAILED) {
        GTEST_SKIP() << "no 4 GiB of address space";
    }
    const std::string_view text(static_cast<const char*>(pages), n);
    string target = at("huge");
    EXPECT_NO_THROW({ auto t = io::async_write_file(target, text); });
    sgcl::collector::force_collect(true);
    EXPECT_NO_THROW({ auto t = io::async_write_file(target, text, write_options{}); });
    sgcl::collector::force_collect(true);
    EXPECT_NO_THROW({ auto t = io::async_append_file(target, text); });
    sgcl::collector::force_collect(true);
    EXPECT_FALSE(io::exists(target)) << "a task dropped unstarted wrote";
    ::munmap(pages, n);
    sgcl::async::scheduler::stop();
}

namespace {
    // One byte more than one read(2) or write(2) takes on macOS (EINVAL above
    // INT_MAX, before anything else; Linux moves at most 0x7ffff000 bytes
    // a call and returns the short count)
    constexpr size_t PastIntMax = size_t(INT_MAX) + 1;

    // A file of n bytes, a hole but for its last byte, 'z': it takes a page
    // of the disk, and a mapping of it no memory until its pages are read.
    // Its bytes are a slice with its owner (io::mapping), where an anonymous
    // mmap would give a raw pointer only
    void make_sparse(const string& path, size_t n) {
        auto f = io::create(path);
        ASSERT_TRUE(f) << f.error().message();
        ASSERT_TRUE(f->truncate(n));
        const byte z[1] = {byte('z')};
        ASSERT_EQ(value_of(f->write_at(z, n - 1)), 1u);
        ASSERT_TRUE(f->close());
    }
}

// One call of more than INT_MAX bytes, each operation as its contract says
// (DESIGN 840): write and write_at write it all, a write(2) or pwrite(2) at a
// time, to /dev/null, which reads none of the pages; read and read_at of a
// file of 3 bytes into a buffer of INT_MAX + 1 give what the file has. At the
// base each failed with EINVAL. Several GB of address space, a few pages of
// memory
TEST_F(IoFile_Tests, OneCallPastIntMax) {
    make_sparse(at("source"), PastIntMax);
    auto source = io::map(at("source"));
    ASSERT_TRUE(source) << source.error().message();
    ASSERT_EQ(source->data().size(), PastIntMax);
    auto null = io::open("/dev/null", open_flags::write);
    ASSERT_TRUE(null) << null.error().message();
    auto w = null->write(source->data());
    ASSERT_TRUE(w) << w.error().message();
    EXPECT_EQ(*w, PastIntMax);
    auto at_zero = null->write_at(source->data(), 0);
    ASSERT_TRUE(at_zero) << at_zero.error().message();
    EXPECT_EQ(*at_zero, PastIntMax);
    ASSERT_TRUE(null->close());

    ASSERT_TRUE(write_file(at("small"), "abc"));
    auto into = io::map(at("source"), map_options{.writable = true, .shared = false});   // a private copy: what is read in stays out of the file
    ASSERT_TRUE(into) << into.error().message();
    auto small = io::open(at("small"));
    ASSERT_TRUE(small);
    auto r = small->read(into->writable_data());
    ASSERT_TRUE(r) << r.error().message();
    EXPECT_EQ(*r, 3u);
    auto ra = small->read_at(into->writable_data(), 1);
    ASSERT_TRUE(ra) << ra.error().message();
    EXPECT_EQ(*ra, 2u);
    EXPECT_EQ(as_text(std::span<const byte>(into->writable_data().data(), 3)), "bcc");   // "abc", then "bc" over it
    ASSERT_TRUE(small->close());
}

// A whole file of INT_MAX + 1 bytes (DESIGN 840): write_file writes it all,
// checked by its size and its last byte; read_full reads it all back into a
// mapping, and read gives at most one call's most. At the base write_file
// failed with EINVAL ("write <path>: Invalid argument"). Peaks at several
// GB: 2 GiB written to the disk through its cache, 2 GiB of the source's
// pages read, 2 GiB of a private mapping written; the file removed here
TEST_F(IoFile_Tests, AWholeFilePastIntMaxWrittenAndReadBack) {
    make_sparse(at("source"), PastIntMax);
    auto source = io::map(at("source"));
    ASSERT_TRUE(source) << source.error().message();
    const string big = at("big");
    auto w = write_file(big, source->data());
    ASSERT_TRUE(w) << w.error().message();
    {
        auto f = io::open(big);
        ASSERT_TRUE(f) << f.error().message();
        EXPECT_EQ(value_of(f->seek(0, seek_from::end)), uint64_t(PastIntMax));
        byte last[1] = {};
        ASSERT_EQ(value_of(f->read_at(last, PastIntMax - 1)), 1u);
        EXPECT_EQ(last[0], byte('z'));

        auto into = io::map(at("source"), map_options{.writable = true, .shared = false});
        ASSERT_TRUE(into) << into.error().message();
        const slice<byte> buffer = into->writable_data();
        buffer[PastIntMax - 1] = byte(0);   // the read puts the 'z' back
        ASSERT_TRUE(f->seek(0));
        auto full = f->read_full(buffer);
        ASSERT_TRUE(full) << full.error().message();
        EXPECT_EQ(*full, PastIntMax);
        EXPECT_EQ(buffer[PastIntMax - 1], byte('z'));
        EXPECT_EQ(buffer[0], byte(0));

        ASSERT_TRUE(f->seek(0));
        auto part = f->read(buffer);
        ASSERT_TRUE(part) << part.error().message();
        EXPECT_GT(*part, 0u);
        EXPECT_LE(*part, size_t(INT_MAX));   // up to n: no more than one call's most
        ASSERT_TRUE(f->close());
    }
    ASSERT_TRUE(io::remove(big));
}

// What io::open returns goes where a file or a handle is wanted, with no
// `*` (DESIGN 220): a file, a stream handle, a task's co_return; a file
// that is not there is thrown as bad_expected_access with the io::error,
// whose what() names the operation and the path
TEST_F(IoFile_Tests, AnOpenedFileGoesWhereAFileIsWanted) {
    ASSERT_TRUE(write_file(at("r"), "abc"));
    io::reader h(io::open(at("r")));
    byte b[3];
    EXPECT_EQ(value_of(h.read(b)), 3u);
    io::file f = io::open(at("r"));
    EXPECT_FALSE(f.is_closed());
    string text = io::read_text(at("r"));
    EXPECT_EQ(text, "abc");
    auto opened = [](string p) -> sgcl::async::task<io::file> {
        co_return io::open(p);
    };
    EXPECT_TRUE(sgcl::async::spawn(opened(at("r"))).wait());
    try {
        io::reader missing(io::open(at("none")));
        ADD_FAILURE() << "no exception";
    } catch (const sgcl::bad_expected_access<io::error>& e) {
        EXPECT_TRUE(e.error().is_not_found());
        EXPECT_NE(std::string(e.what()).find("none"), std::string::npos) << e.what();
    }
}

// io::file is a handle: one tracked word to the state, the copies sharing
// one file; a stream made of it binds the state, so the handle may be a
// temporary; an empty handle makes an empty stream; a global or a std
// container holds it through a root_ptr to the handle
TEST_F(IoFile_Tests, TheFileIsAHandle) {
    static_assert(sizeof(io::file) == sizeof(sgcl::tracked_ptr<void>));
    ASSERT_TRUE(write_file(at("h"), "handle"));
    io::file f = io::open(at("h"));
    io::file copy = f;
    EXPECT_TRUE(copy == f);
    io::file other = io::open(at("h"));
    EXPECT_FALSE(other == f);                           // another open, another file
    byte b[3];
    ASSERT_EQ(value_of(copy.read(b)), 3u);
    ASSERT_EQ(value_of(f.read(b)), 3u);                          // one position: the copy read the first three
    EXPECT_EQ(as_text(b), "dle");
    ASSERT_TRUE(copy.close());
    EXPECT_TRUE(f.is_closed());

    io::reader from_temporary(io::file(io::open(at("h"))));
    sgcl::collector::force_collect(true);
    EXPECT_EQ(std::string_view(value_of(from_temporary.read_all_text())), "handle");
    EXPECT_GE(from_temporary.fd(), 0);

    io::file none;
    EXPECT_FALSE(none);
    EXPECT_FALSE(io::reader(none));
    EXPECT_FALSE(io::writer(none));

    sgcl::root_ptr<io::file> kept = sgcl::make_tracked<io::file>(io::open(at("h")));
    sgcl::collector::force_collect(true);
    EXPECT_EQ(std::string_view(value_of(kept->read_all_text())), "handle");
    io::file again = *kept;
    EXPECT_TRUE(again == *kept);
}
