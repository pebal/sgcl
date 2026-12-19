//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// io::command and look_path where a child could get the wrong thing
// (DESIGN 540, P12): look_path never answers with the working directory's
// file (Go's ErrDot; audit io-slog 4); the child's three streams made from
// sources among 0..2 in any order (io-slog 5); an open file in
// non-blocking mode put in blocking mode before the child gets it, as Go's
// File.Fd() puts it, the program's file served by the blocking pool from
// then on (io-slog 7);
// argv[0] the name as given, a NUL or a '=' in a key refused, a relative
// path under dir (io-slog 22); no descriptor another thread makes while a
// child is forked reaching that child (the fork lock, io-slog 6). The
// suite's name starts with IoExec, so ctest's tests_io_file_limit runs it
// at a soft limit of 256 too, where every child is made by the fork.
#if !defined(_WIN32)

#include <tests/types.h>
#include <tests/common/temp_dir.h>

using namespace sgcl::async;

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <fcntl.h>
#include <string>
#include <thread>
#include <unistd.h>
#include <vector>

namespace {
    using namespace sgcl::io;
    namespace io = sgcl::io;
    using namespace std::chrono_literals;

    struct IoExecStreams_Tests : testing::Test {
        std::string _dir;
        std::string _path;
        bool _had_path = false;
        int _cwd = -1;

        void SetUp() override {
            _dir = io::make_temp_dir(sgcl_test::temp_root_str(), "sgcl-exec-streams-*").value().str();
            const char* p = std::getenv("PATH");
            _had_path = p != nullptr;
            _path = p ? p : "";
            _cwd = ::open(".", O_RDONLY | O_DIRECTORY | O_CLOEXEC);
        }

        void TearDown() override {
            if (_had_path) {
                ::setenv("PATH", _path.c_str(), 1);
            } else {
                ::unsetenv("PATH");
            }
            if (_cwd >= 0) {
                EXPECT_EQ(::fchdir(_cwd), 0);
                ::close(_cwd);
            }
            io::remove_all(dir());
        }

        string dir() const {
            return string(_dir);
        }

        string at(const std::string& name) const {
            return path::join(dir(), string(name));
        }

        // an executable script that prints its own name's line
        void tool(const std::string& name, const std::string& says) {
            ASSERT_TRUE(io::write_file(at(name), string("#!/bin/sh\necho " + says + "\n"), io::permissions(0755)));
        }
    };

    // The program's own descriptors 1 and 2 sent to two files while a
    // function runs, then given back: what the child wrote to "the
    // program's stdout" and "stderr". Nothing may print meanwhile (an
    // EXPECT's message would land in the file): the function returns what
    // it saw, checked after
    struct Redirected {
        std::string out;
        std::string err;
    };

    template<class F>
    Redirected with_standard_streams_in_files(const std::string& dir, F f) {
        const std::string out_path = dir + "/program-stdout";
        const std::string err_path = dir + "/program-stderr";
        std::fflush(nullptr);
        const int saved_out = ::dup(1);
        const int saved_err = ::dup(2);
        const int o = ::open(out_path.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
        const int e = ::open(err_path.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
        ::dup2(o, 1);
        ::dup2(e, 2);
        ::close(o);
        ::close(e);
        f();
        std::fflush(nullptr);
        ::dup2(saved_out, 1);
        ::dup2(saved_err, 2);
        ::close(saved_out);
        ::close(saved_err);
        Redirected r;
        r.out = std::string(io::read_text(string(out_path)).value().as_string_view());
        r.err = std::string(io::read_text(string(err_path)).value().as_string_view());
        return r;
    }

    // The descriptors a child has: /dev/fd listed by ls (its own listing's
    // descriptor among them, the same in every run)
    std::string descriptors_of_a_child() {
        io::command ls("/bin/sh", "-c", "exec /bin/ls /dev/fd");
        auto out = ls.output();
        return out ? std::string(out->as_string_view()) : std::string("failed: ") + std::string(out.error().message().as_string_view());
    }
}

// The audit's case: with PATH empty (or unset, or holding "", "." or a
// relative directory) the working directory was searched and "./foo" run.
// Fails before: look_path("foo") answers "./foo"
TEST_F(IoExecStreams_Tests, LookPathNeverAnswersWithTheWorkingDirectory) {
    tool("sgcl-probe-tool", "planted");
    ASSERT_TRUE(io::mkdir(at("bin")));
    tool("bin/sgcl-probe-tool", "relative");
    ASSERT_EQ(::chdir(_dir.c_str()), 0);
    for (const char* p : {"", ":", ".", "::", ":/usr/bin", "/usr/bin:", "./", "bin", "bin:/usr/bin"}) {
        ::setenv("PATH", p, 1);
        auto found = look_path("sgcl-probe-tool");
        ASSERT_FALSE(found) << "PATH=\"" << p << "\": " << found->as_string_view();
        EXPECT_EQ(found.error().code(), errc::not_found) << p;
        // and a command by that name does not start
        io::command c("sgcl-probe-tool");
        auto started = c.start();
        ASSERT_FALSE(started) << p;
        EXPECT_EQ(started.error().code(), errc::not_found) << p;
        EXPECT_FALSE(c.process) << p;
    }
    ::unsetenv("PATH");
    EXPECT_EQ(error_of(look_path("sgcl-probe-tool")).code(), errc::not_found);
    EXPECT_EQ(error_of(look_path("sh")).code(), errc::not_found);   // no PATH: no directory at all
    // an absolute entry finds it, by its absolute path
    ::setenv("PATH", (_dir + "/bin").c_str(), 1);
    auto absolute = look_path("sgcl-probe-tool");
    ASSERT_TRUE(absolute) << absolute.error().message();
    EXPECT_EQ(*absolute, at("bin/sgcl-probe-tool"));
    // a relative entry first, an absolute one after: Go's ErrDot stops at the first
    ::setenv("PATH", ("bin:" + _dir + "/bin").c_str(), 1);
    EXPECT_EQ(error_of(look_path("sgcl-probe-tool")).code(), errc::not_found);
    // a name with a separator is the caller's: "./x" is looked at as given
    EXPECT_EQ(value_of(look_path("./sgcl-probe-tool")), "./sgcl-probe-tool");
    // a NUL in the name: invalid_path, as every io path (DESIGN 997), never a name cut at it
    EXPECT_EQ(error_of(look_path(string(std::string("sh\0x", 4)))).code(), errc::invalid_path);
}

// The audit's case: out = the program's stderr and err = its stdout. The
// steps ran in turn: dup2(2, 1), then dup2(1, 2), and both streams went to
// stderr. Fails before: the program's stdout gets nothing
TEST_F(IoExecStreams_Tests, SwappedStandardStreams) {
    bool ran = false;
    const Redirected r = with_standard_streams_in_files(_dir, [&] {
        io::command c("/bin/sh", "-c", "echo to-out; echo to-err >&2");
        c.out = io::stderr;
        c.err = io::stdout;
        ran = bool(c.run());
    });
    EXPECT_TRUE(ran);
    EXPECT_EQ(r.out, "to-err\n");
    EXPECT_EQ(r.err, "to-out\n");
}

// The audit's other case: out a file (descriptor 5 or so), err the
// program's stdout: dup2(5, 1), then dup2(1, 2) made stderr the file too.
// Fails before: "e" lands in the file, the program's stdout gets nothing
TEST_F(IoExecStreams_Tests, ErrToTheProgramsStdoutWhileOutIsAFile) {
    auto f = io::create(at("out.txt"));
    ASSERT_TRUE(f);
    bool ran = false;
    const Redirected r = with_standard_streams_in_files(_dir, [&] {
        io::command c("/bin/sh", "-c", "echo o; echo e >&2");
        c.out = *f;
        c.err = io::stdout.file();   // the program's stdout as a file: its descriptor held while it is duplicated
        ran = bool(c.run());
    });
    ASSERT_TRUE(f->close());
    EXPECT_TRUE(ran);
    EXPECT_EQ(value_of(io::read_text(at("out.txt"))), "o\n");
    EXPECT_EQ(r.out, "e\n");
    EXPECT_EQ(r.err, "");
    // in = the program's stdout's file is no input; in from a file, out and
    // err the program's two, each in its place
    ASSERT_TRUE(io::write_file(at("in.txt"), "input\n"));
    auto in = io::open(at("in.txt"));
    ASSERT_TRUE(in);
    const Redirected r2 = with_standard_streams_in_files(_dir, [&] {
        io::command c("/bin/sh", "-c", "cat; echo e >&2");
        c.in = *in;
        c.out = io::stdout.file();
        c.err = io::stderr.file();
        ran = bool(c.run());
    });
    EXPECT_TRUE(ran);
    EXPECT_EQ(r2.out, "input\n");
    EXPECT_EQ(r2.err, "e\n");
    // the same writer, the program's stderr, for both
    const Redirected r3 = with_standard_streams_in_files(_dir, [&] {
        io::command c("/bin/sh", "-c", "echo o; echo e >&2");
        c.out = io::stderr;
        c.err = io::stderr;
        ran = bool(c.run());
    });
    EXPECT_TRUE(ran);
    EXPECT_EQ(r3.out, "");
    EXPECT_EQ(r3.err, "o\ne\n");
}

// The audit's case: an io::pipe end as the child's stdin. Its open file is
// non-blocking (the reactor serves it), and the child shared that mode: cat
// read before anything was written and failed with EAGAIN. Fails before:
// cat's "Resource temporarily unavailable", exit status 1. Now the open
// file is put in blocking mode as Go's File.Fd() puts it, and the program's
// end of it served by the blocking pool from then on
TEST_F(IoExecStreams_Tests, APipeEndAsStdin) {
    auto p = io::pipe();
    ASSERT_TRUE(p);
    io::command cat("/bin/cat");
    io::buffer got;
    cat.in = p->read;
    cat.out = got;
    ASSERT_TRUE(cat.start());
    std::this_thread::sleep_for(100ms);   // cat reads now, with nothing there yet
    ASSERT_TRUE(p->write.write(string("x")));
    ASSERT_TRUE(p->write.close());
    auto waited = cat.wait();
    ASSERT_TRUE(waited) << waited.error().message() << " " << cat.captured_err;
    EXPECT_EQ(got.text(), "x");
    ASSERT_TRUE(cat.state);
    EXPECT_TRUE(cat.state->success());
    // as Go's File.Fd(): the open file the child shared is blocking now, and
    // the program's end of it served by the blocking pool
    EXPECT_FALSE(p->read.is_nonblocking());
    EXPECT_FALSE(::fcntl(p->read.fd(), F_GETFL) & O_NONBLOCK);
    EXPECT_TRUE(p->write.is_closed());
    // a pipe end as the child's stdout: the child's writes never EAGAIN,
    // more than a pipe holds written while the program reads late (its own
    // read end, another open file, stays non-blocking)
    auto q = io::pipe();
    ASSERT_TRUE(q);
    io::command big("/bin/sh", "-c", "head -c 300000 /dev/zero");
    big.out = q->write;
    ASSERT_TRUE(big.start());
    std::this_thread::sleep_for(100ms);   // the pipe full, nobody reading yet
    size_t total = 0;
    std::vector<std::byte> chunk(65536);
    while (total < 300000) {
        auto n = q->read.read(sgcl::span<std::byte>(chunk.data(), chunk.size()));
        ASSERT_TRUE(n) << n.error().message();
        if (*n == 0) {
            break;
        }
        total += *n;
    }
    auto ended = big.wait();
    ASSERT_TRUE(ended) << ended.error().message();
    EXPECT_EQ(total, 300000u);
    EXPECT_TRUE(q->read.is_nonblocking());
    EXPECT_FALSE(q->write.is_nonblocking());
    // a pipeline: one child's stdout pipe the other's stdin, the program's
    // copy closed after the starts (the page of command shows it)
    io::command producer("/bin/sh", "-c", "sleep 0.1; echo late");
    io::command consumer("/bin/cat");
    io::file between = producer.stdout_pipe().value();
    consumer.in = between;
    io::buffer out;
    consumer.out = out;
    ASSERT_TRUE(producer.start());
    ASSERT_TRUE(consumer.start());
    ASSERT_TRUE(between.close());
    ASSERT_TRUE(producer.wait());
    auto consumed = consumer.wait();
    ASSERT_TRUE(consumed) << consumed.error().message();
    EXPECT_EQ(out.text(), "late\n");
}

// A pty's master as the child's stdin: open in non-blocking mode and a
// terminal device, so a rule that changed the mode only of what is no
// terminal left it non-blocking. Fails before: the shell's read gets
// EAGAIN and the line never comes
TEST_F(IoExecStreams_Tests, APtyMasterAsStdin) {
    io::pty p = io::open_pty().value();
    io::command sh("/bin/sh", "-c", "read line; echo \"got $line\"");
    io::buffer got;
    sh.in = p;
    sh.out = got;
    ASSERT_TRUE(sh.start());
    std::this_thread::sleep_for(100ms);   // the shell reads now, with nothing there yet
    io::file typed = p.terminal();
    ASSERT_TRUE(typed.write(string("typed\n")));   // what the terminal end writes, the master reads
    auto waited = sh.wait();
    ASSERT_TRUE(waited) << waited.error().message();
    EXPECT_TRUE(got.text().starts_with("got typed")) << got.text().as_string_view();
    ASSERT_TRUE(sh.state);
    EXPECT_TRUE(sh.state->success());
    (void)p.close();
}

// argv[0] is the name as given (Go's Args[0]), not the path look_path found.
// Fails before: "/bin/sh"
TEST_F(IoExecStreams_Tests, Argv0IsTheNameAsGiven) {
    io::command bare("sh", "-c", "echo $0");
    EXPECT_EQ(value_of(bare.output()), "sh\n");
    EXPECT_TRUE(bare.path.starts_with("/"));   // path is what was found
    io::command full("/bin/sh", "-c", "echo $0");
    EXPECT_EQ(value_of(full.output()), "/bin/sh\n");
    io::command renamed("sh", "-c", "echo $0");
    renamed.argv0 = string("other");
    EXPECT_EQ(value_of(renamed.output()), "other\n");
}

// A NUL where the system takes a C string, and a key with '=' (or empty),
// are refused before anything is made. Fails before: the argument cut at
// the NUL, "A=B=v" setting A. A NUL in a path (the program, dir, argv0) is
// invalid_path, as every io path (DESIGN 997); in the text of an argument
// or the environment invalid_argument
TEST_F(IoExecStreams_Tests, ANulOrAnEqualsSignRefused) {
    auto refused_as = [](io::command& c, const char* what, auto code) {
        auto r = c.run();
        ASSERT_FALSE(r) << what;
        EXPECT_EQ(r.error().code(), code) << what;
        EXPECT_EQ(r.error().op(), "start") << what;
        EXPECT_FALSE(c.process) << what;
    };
    auto refused = [&](io::command& c, const char* what) {
        refused_as(c, what, std::errc::invalid_argument);
    };
    auto refused_path = [&](io::command& c, const char* what) {
        refused_as(c, what, io::errc::invalid_path);
    };
    io::command arg("/bin/echo", string(std::string("a\0b", 3)));
    refused(arg, "argument");
    io::command key("/bin/sh", "-c", "echo $A");
    key.env = vector<pair<string, string>>{{string("A=B"), string("v")}};
    refused(key, "key with =");
    io::command empty_key("/bin/sh", "-c", "true");
    empty_key.env = vector<pair<string, string>>{{string(""), string("v")}};
    refused(empty_key, "empty key");
    io::command value("/bin/sh", "-c", "true");
    value.env = vector<pair<string, string>>{{string("K"), string(std::string("a\0b", 3))}};
    refused(value, "value");
    io::command key_nul("/bin/sh", "-c", "true");
    key_nul.env = vector<pair<string, string>>{{string(std::string("K\0x", 3)), string("v")}};
    refused(key_nul, "key with NUL");
    io::command in_dir("/bin/sh", "-c", "true");
    in_dir.dir = string(std::string("/tmp\0x", 6));
    refused_path(in_dir, "dir");
    io::command named(string(std::string("/bin/sh\0x", 9)), "-c", "true");
    refused_path(named, "path");
    io::command zero("/bin/sh", "-c", "true");
    zero.argv0 = string(std::string("a\0", 2));
    refused_path(zero, "argv0");
    // a value with '=' is a value; an environment of good keys runs
    io::command good("/bin/sh", "-c", "echo \"$A|$B\"");
    good.env = vector<pair<string, string>>{{string("A"), string("x=y")}, {string("B"), string("")}};
    EXPECT_EQ(value_of(good.output()), "x=y|\n");
}

// A relative path with a separator is the child's, after it changed to
// dir, and is looked for there (Go: "relative to Dir"). Fails before: it
// was looked for in the program's working directory, not_found
TEST_F(IoExecStreams_Tests, ARelativePathIsLookedForUnderDir) {
    ASSERT_TRUE(io::mkdir(at("sub")));
    tool("sub/sgcl-sub-tool", "ran-in-sub");
    io::command c("./sgcl-sub-tool");
    c.dir = at("sub");
    EXPECT_EQ(value_of(c.output()), "ran-in-sub\n");
    // a file of that name only in the program's directory: not the child's
    tool("sgcl-top-tool", "top");
    ASSERT_EQ(::chdir(_dir.c_str()), 0);
    io::command top("./sgcl-top-tool");
    top.dir = at("sub");
    auto r = top.start();
    ASSERT_FALSE(r);
    EXPECT_EQ(r.error().code(), errc::not_found);
    // with no dir, the program's own directory
    io::command here("./sgcl-top-tool");
    EXPECT_EQ(value_of(here.output()), "top\n");
}

// No descriptor another thread makes while a child is forked reaches that
// child: io::pipe marks its ends close-on-exec under the fork lock's shared
// side, the fork takes it exclusively. A thread makes and closes pipes as
// fast as it can while children list their descriptors; every listing must
// be the first one's. Fails before (most runs): a pipe end of the other
// thread in some child's list, kept across its exec
TEST_F(IoExecStreams_Tests, NoDescriptorOfAnotherThreadInAChild) {
    const std::string baseline = descriptors_of_a_child();
    ASSERT_EQ(baseline.find("failed"), std::string::npos) << baseline;
    std::atomic<bool> stop{false};
    std::atomic<int> pipes{0};
    std::thread maker([&] {
        while (!stop.load(std::memory_order_relaxed)) {
            auto p = io::pipe();   // the handles on this thread's own stack
            if (p) {
                (void)p->read.close();
                (void)p->write.close();
                pipes.fetch_add(1, std::memory_order_relaxed);
            }
        }
    });
    int differing = 0;
    std::string first_difference;
    for (int i = 0; i < 200; ++i) {
        const std::string now = descriptors_of_a_child();
        if (now != baseline) {
            if (!differing) {
                first_difference = now;
            }
            ++differing;
        }
    }
    stop.store(true);
    maker.join();
    EXPECT_GT(pipes.load(), 0);
    EXPECT_EQ(differing, 0) << "baseline:\n" << baseline << "a child's:\n" << first_difference;
}

#endif
