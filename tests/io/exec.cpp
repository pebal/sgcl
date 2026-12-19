//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// exec: command, process, process_state, look_path — a child made with
// posix_spawn, its streams as the library's, its end waited for on the
// reactor.
#include <tests/types.h>
#include <tests/common/temp_dir.h>
#include <tests/common/eventually.h>
#include <tests/common/refused_start.h>

using namespace sgcl::async;

#include <chrono>
#include <csignal>
#include <string>
#include <thread>

namespace {
    using namespace sgcl::io;
    namespace io = sgcl::io;
    using namespace std::chrono_literals;

    struct IoExec_Tests : testing::Test {
        std::string _dir;

        void SetUp() override {
            auto d = make_temp_dir(sgcl_test::temp_root_str(), "sgcl-exec-*");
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
}

TEST_F(IoExec_Tests, LookPath) {
    auto sh = look_path("sh");
    ASSERT_TRUE(sh) << sh.error().message();
    EXPECT_TRUE(sh->starts_with("/") && sh->ends_with("/sh"));
    EXPECT_EQ(value_of(look_path(*sh)), *sh);                       // a path with a separator: itself, when executable
    auto none = look_path("no-such-program-sgcl");
    ASSERT_FALSE(none);
    EXPECT_EQ(none.error().code(), errc::not_found);
    EXPECT_TRUE(none.error().is_not_found());                       // the predicate answers the module's own code too
    EXPECT_FALSE(look_path("/no/such/dir/sh"));
    EXPECT_FALSE(look_path(dir()));                                 // a directory is not executable
}

TEST_F(IoExec_Tests, RunOutputAndTheExitStatus) {
    io::command echo("echo", "hello", "world");
    auto out = echo.output();
    ASSERT_TRUE(out) << out.error().message();
    EXPECT_EQ(*out, "hello world\n");
    EXPECT_TRUE(echo.path.starts_with("/") && echo.path.ends_with("/echo"));   // found in PATH
    ASSERT_TRUE(echo.state);
    EXPECT_TRUE(echo.state->success() && echo.state->exited() && echo.state->exit_code() == 0 && !echo.state->signaled());
    EXPECT_EQ(echo.state->to_string(), "exit status 0");
    EXPECT_EQ(echo.state->pid(), echo.process.pid());
    // the process is a handle: empty until start(), the copies one process
    static_assert(sizeof(io::process) == sizeof(sgcl::tracked_ptr<void>));
    io::command idle("true");
    EXPECT_FALSE(idle.process);
    io::process same = echo.process;
    EXPECT_TRUE(same == echo.process);
    EXPECT_EQ(error_of(same.wait()).code(), errc::process_done);   // waited for by output(): through the copy too

    // A failure status is an error, the code in the state, the standard
    // error captured for the message
    io::command failing("sh", "-c", "echo oops >&2; exit 3");
    auto r = failing.output();
    ASSERT_FALSE(r);
    EXPECT_TRUE(r.error().is_exit_status());
    EXPECT_EQ(r.error().code(), errc::exit_status);
    ASSERT_TRUE(failing.state);
    EXPECT_EQ(failing.state->exit_code(), 3);
    EXPECT_EQ(failing.state->to_string(), "exit status 3");
    EXPECT_EQ(failing.captured_err, "oops\n");
    // the captures let go of: out and err empty again, as output() found
    // them, the output kept once, in the string (before: out and err kept
    // the buffers the output was gathered in for the command's life)
    EXPECT_FALSE(echo.out);
    EXPECT_FALSE(echo.err);
    EXPECT_FALSE(failing.out);
    EXPECT_FALSE(failing.err);

    // run: no capture, the null device for every stream
    io::command t("true");
    EXPECT_TRUE(t.run());
    io::command f("false");
    auto fr = f.run();
    ASSERT_FALSE(fr);
    EXPECT_EQ(f.state->exit_code(), 1);

    // A program that is not there fails at start
    io::command none("no-such-program-sgcl");
    auto nr = none.run();
    ASSERT_FALSE(nr);
    EXPECT_EQ(nr.error().code(), errc::not_found);
    EXPECT_FALSE(none.process);

    // Once
    EXPECT_FALSE(t.start());
    EXPECT_EQ(error_of(t.wait()).code(), errc::process_done);
}

TEST_F(IoExec_Tests, TheArgumentsTheDirectoryAndTheEnvironment) {
    io::command args("sh", "-c", "printf '%s|' \"$0\" \"$@\"", "zero", "one two", "three");
    auto out = args.output();
    ASSERT_TRUE(out) << out.error().message();
    EXPECT_EQ(*out, "zero|one two|three|");

    io::command from_vector("printf", vector<string>{"%s-%s", "a", "b"});
    EXPECT_EQ(value_of(from_vector.output()), "a-b");

    io::command argv0("sh", "-c", "echo $0");
    argv0.argv0 = "renamed";
    EXPECT_EQ(value_of(argv0.output()), "renamed\n");

    io::command pwd("pwd");
    pwd.dir = dir();
    auto where = pwd.output();
    ASSERT_TRUE(where) << where.error().message();
    EXPECT_TRUE(where->trim() == dir() || where->trim().ends_with(path::base(dir())));   // /private/tmp against /tmp on macOS

    io::command bad_dir("pwd");
    bad_dir.dir = at("missing");
    EXPECT_FALSE(bad_dir.run());

    io::command env("sh", "-c", "echo \"$SGCL_EXEC_TEST-$HOME\"");
    env.env = vector<pair<string, string>>{{"SGCL_EXEC_TEST", "set"}};   // the whole environment: HOME is gone
    EXPECT_EQ(value_of(env.output()), "set-\n");
    io::command inherited("sh", "-c", "echo \"$SGCL_EXEC_TEST\"");
    ::setenv("SGCL_EXEC_TEST", "inherited", 1);
    EXPECT_EQ(value_of(inherited.output()), "inherited\n");
    ::unsetenv("SGCL_EXEC_TEST");
}

TEST_F(IoExec_Tests, TheStreamsAsFilesBuffersAndPipes) {
    // A buffer as the input: copied through a pipe by a task; a buffer as
    // the output: the pipe drained into it
    io::command tr("tr", "a-z", "A-Z");
    buffer input(string("quiet please\n"));
    buffer output;
    tr.in = input;
    tr.out = output;
    ASSERT_TRUE(tr.run()) << "tr";
    EXPECT_EQ(output.text(), "QUIET PLEASE\n");

    // A file as the output: the descriptor inherited, no task
    auto log = create(at("log"));
    ASSERT_TRUE(log);
    io::command to_file("sh", "-c", "echo to a file; echo and an error >&2");
    to_file.out = *log;
    to_file.err = *log;                          // the same file for both: one descriptor
    ASSERT_TRUE(to_file.run());
    (void)log->close();
    EXPECT_EQ(value_of(read_text(at("log"))), "to a file\nand an error\n");

    // A file as the input
    ASSERT_TRUE(write_file(at("in"), string("3\n1\n2\n")));
    auto in = open(at("in"));
    ASSERT_TRUE(in);
    io::command sort("sort");
    sort.in = *in;
    EXPECT_EQ(value_of(sort.output()), "1\n2\n3\n");

    // combined_output: one pipe for both, in the order written
    io::command both("sh", "-c", "echo one; echo two >&2; echo three");
    EXPECT_EQ(value_of(both.combined_output()), "one\ntwo\nthree\n");
    EXPECT_FALSE(both.out);
    EXPECT_FALSE(both.err);

    // The same buffer in out and err: one pipe too
    io::command same("sh", "-c", "echo x; echo y >&2");
    buffer joined;
    same.out = joined;
    same.err = joined;
    ASSERT_TRUE(same.run());
    EXPECT_EQ(joined.text(), "x\ny\n");

    // More than a pipe holds, both ways: the copying tasks keep the child
    // from blocking on a full pipe
    std::string big(1 << 20, 'z');
    io::command cat("cat");
    cat.in = make_tracked<buffer>(string(big));
    auto echoed = cat.output();
    ASSERT_TRUE(echoed) << echoed.error().message();
    EXPECT_EQ(echoed->size(), big.size());
}

TEST_F(IoExec_Tests, ThePipesOfTheProgramsOwn) {
    // stdin_pipe: the program writes, the child reads
    io::command wc("wc", "-c");
    auto in = wc.stdin_pipe();
    ASSERT_TRUE(in) << in.error().message();
    buffer out;
    wc.out = out;
    ASSERT_TRUE(wc.start());
    ASSERT_TRUE(in->write("twelve chars"));
    ASSERT_TRUE(in->close());                    // the end of the input
    ASSERT_TRUE(wc.wait());
    EXPECT_EQ(out.text().trim(), "12");

    // stdout_pipe: the child writes, the program reads it to the end, then waits
    io::command seq("sh", "-c", "for i in 1 2 3; do echo line $i; done");
    auto from = seq.stdout_pipe();
    ASSERT_TRUE(from);
    ASSERT_TRUE(seq.start());
    buffered_reader lines(*from);
    size_t n = 0;
    for (auto line : lines.lines()) {
        EXPECT_TRUE(line.starts_with("line "));
        ++n;
    }
    EXPECT_EQ(n, 3u);
    ASSERT_TRUE(seq.wait());
    EXPECT_TRUE(from->is_closed());              // wait closed it

    // stderr_pipe
    io::command err("sh", "-c", "echo to stderr >&2");
    auto e = err.stderr_pipe();
    ASSERT_TRUE(e);
    ASSERT_TRUE(err.start());
    auto text = e->read_all_text();
    ASSERT_TRUE(text);
    EXPECT_EQ(*text, "to stderr\n");
    ASSERT_TRUE(err.wait());

    // A pipe asked for twice, or after the stream was set, is refused
    io::command twice("true");
    twice.in = make_tracked<buffer>();
    EXPECT_FALSE(twice.stdin_pipe());
}

// The program's own writes to a pipe without a reader are EPIPE, not
// SIGPIPE (file.cpp); the child's end of a pipe is left as a program
// expects its standard output: `yes` ends by the signal when the program
// stops reading, as under a shell's `yes | head`
TEST_F(IoExec_Tests, TheChildKeepsSigpipe) {
    io::command yes("yes");
    auto from = yes.stdout_pipe();
    ASSERT_TRUE(from);
    ASSERT_TRUE(yes.start());
    byte some[100];
    ASSERT_TRUE(from->read_full(some));
    ASSERT_TRUE(from->close());   // the program stops reading
    EXPECT_FALSE(yes.wait());
    ASSERT_TRUE(yes.state);
    EXPECT_TRUE(yes.state->signaled()) << yes.state->to_string();
    EXPECT_EQ(yes.state->signal(), SIGPIPE);
    EXPECT_EQ(yes.state->to_string(), "signal: broken pipe");
}

TEST_F(IoExec_Tests, TheProcessItsSignalsAndTheStop) {
    io::command sleeping("sleep", "30");
    ASSERT_TRUE(sleeping.start());
    ASSERT_TRUE(sleeping.process);
    EXPECT_GT(sleeping.process.pid(), 0);
    EXPECT_TRUE(sleeping.process.signal(SIGTERM));
    auto r = sleeping.wait();
    ASSERT_FALSE(r);
    EXPECT_TRUE(r.error().is_exit_status());
    ASSERT_TRUE(sleeping.state);
    EXPECT_TRUE(sleeping.state->signaled() && !sleeping.state->exited());
    EXPECT_EQ(sleeping.state->signal(), SIGTERM);
    EXPECT_EQ(sleeping.state->exit_code(), -1);
    EXPECT_EQ(sleeping.state->to_string(), "signal: terminated");   // Go's text of the signal, the same on every system
    EXPECT_EQ(error_of(sleeping.process.kill()).code(), errc::process_done);   // waited for: no signal to it

    // kill
    io::command killed("sleep", "30");
    ASSERT_TRUE(killed.start());
    EXPECT_TRUE(killed.process.kill());
    EXPECT_FALSE(killed.wait());
    EXPECT_EQ(killed.state->signal(), SIGKILL);
    EXPECT_EQ(killed.state->to_string(), "signal: killed");

    // The stop token: the child killed when the stop is requested
    stop_source source;
    io::command stopped("sleep", "30");
    stopped.stop = source.token();
    ASSERT_TRUE(stopped.start());
    std::thread requester([&] {
        std::this_thread::sleep_for(50ms);
        source.request_stop();
    });
    auto sr = stopped.wait();
    requester.join();
    // killed by the stop: the signal says so, and not the time (a bound of
    // 5 s before; a child the stop missed exits by itself after its 30 s,
    // with no signal)
    EXPECT_FALSE(sr);
    EXPECT_EQ(stopped.state->signal(), SIGKILL);

    // A stop requested before the start: killed at once
    stop_source early;
    early.request_stop();
    io::command never("sleep", "30");
    never.stop = early.token();
    ASSERT_TRUE(never.start());
    EXPECT_FALSE(never.wait());
    EXPECT_EQ(never.state->signal(), SIGKILL);

    // release: nothing more from the object
    io::command released("true");
    ASSERT_TRUE(released.start());
    EXPECT_TRUE(released.process.release());
    EXPECT_EQ(error_of(released.process.wait()).code(), errc::process_done);
    (void)::waitpid(released.process.pid(), nullptr, 0);   // reaped by hand, as release leaves it to the program

    // A process group of its own: the shell and its child both end on
    // a signal to the group
    io::command group("sh", "-c", "sleep 30; echo never");
    group.set_pgid = true;
    ASSERT_TRUE(group.start());
    std::this_thread::sleep_for(50ms);
    EXPECT_EQ(::kill(-group.process.pid(), SIGTERM), 0);
    EXPECT_FALSE(group.wait());
    EXPECT_EQ(group.state->signal(), SIGTERM);
}

TEST_F(IoExec_Tests, TheWaitDelay) {
    // A child that ends but leaves a grandchild holding its stdout: with
    // no delay the wait would hang on the pipe; with a delay it ends the
    // copying, reports the delay and closes the pipe
    // The grandchild holds the pipe for 10 s, far past the delay of 200
    // ms (2 s before, a race a loaded machine's late timer could lose: the
    // pipe closed by the grandchild's end and no delay reported); the
    // error says the delay ended the wait (a bound of 5 s on the time
    // before)
    io::command leaving("sh", "-c", "sleep 10 & echo started");
    leaving.wait_delay = 200ms;
    buffer out;
    leaving.out = out;
    auto r = leaving.run();
    ASSERT_FALSE(r);
    EXPECT_EQ(r.error().code(), errc::wait_delay);
    EXPECT_TRUE(leaving.state && leaving.state->success());   // the shell itself exited 0
    EXPECT_EQ(out.text(), "started\n");
}

namespace {
    task<string> async_case() {
        io::command echo("echo", "from a task");
        auto out = co_await echo.async_output();
        if (!out) {
            co_return out.error().message();
        }
        io::command tr("tr", "a-z", "A-Z");
        tr.in = make_tracked<buffer>(string("piped\n"));
        auto upper = co_await tr.async_output();
        if (!upper) {
            co_return upper.error().message();
        }
        io::command failing("sh", "-c", "exit 7");
        auto fr = co_await failing.async_run();
        io::command sleeping("sleep", "30");
        if (!sleeping.start()) {
            co_return "start";
        }
        (void)sleeping.process.signal(SIGTERM);
        auto sr = co_await sleeping.async_wait();
        co_return string(out->trim()) + "|" + string(upper->trim()) + "|" + to_string(failing.state->exit_code()) + "|" + (fr ? "ok" : "err") + "|" + to_string(sleeping.state->signal());
    }

    // n children that meet: each adds a line to the file `marks`, then waits
    // until the file has n lines and prints its number. They end only when
    // all n are alive at once, so the count of the right numbers is n only
    // when the n children were started and waited for together: a parent
    // that waited for each before starting the next would leave the first
    // waiting for the others, and it gives up after about 30 s ("late").
    // Counted, not timed (RULES pitfall 3): a child made by fork under
    // TSan (the tests_io_file_limit run) takes about 190 ms, twenty of them
    // longer than any bound a burst of short sleeps could be given
    task<size_t> many_at_once(int n, string marks) {
        vector<task<expected<string, io::error>>> outputs;
        vector<io::command> commands;
        for (int i : range(n)) {
            const string meet = "echo x >> \"$0\"; k=0; until [ $(wc -l < \"$0\") -ge " + to_string(n) +
                                " ]; do k=$((k + 1)); if [ $k -gt 3000 ]; then echo late; exit 0; fi; sleep 0.01; done; echo " + to_string(i);
            commands.push_back(io::command("sh", "-c", meet, marks));
        }
        for (auto& c : commands) {
            outputs.push_back(spawn(c.async_output()));
        }
        size_t ok = 0;
        for (int i : range(n)) {
            auto r = co_await outputs[i];
            ok += r && r->trim() == to_string(i);
        }
        co_return ok;
    }
}

TEST_F(IoExec_Tests, FromATask) {
    auto t = sgcl::async::spawn(async_case());
    EXPECT_EQ(t.wait(), "from a task|PIPED|7|err|15");

    // Twenty children at once, waited for on the reactor: all twenty alive
    // together, each ending only when the others have started
    auto ok = sgcl::async::spawn(many_at_once(20, at("marks")));
    EXPECT_EQ(ok.wait(), 20u);
}

// DESIGN 1130: a command with a stop token has a task that waits for the stop
// or the command's end (_watch_stop); wait()'s end (_finish, noexcept) closes
// the channel that task waits on. Where the workers are stopped and their
// start refused, the close's wake threw std::system_error through the
// noexcept and ended the program (std::terminate). Now the wake is quiet:
// the task is queued for the workers' next start, and wait() returns the
// command's end
TEST_F(IoExec_Tests, AWaitWhereTheWorkersCannotStartQueuesTheStopsWatcher) {
    stop_source parent;
    stop_source child(parent.token());   // a child's state counts the waits on it (StopState::holds)
    const auto& state = sgcl::async::detail::StopAccess::state(child);
    io::command c("sleep", "0.2");
    c.stop = child.token();
    ASSERT_TRUE(c.start());
    ASSERT_TRUE(test_wait::eventually([&] { return state->holds.load() == 1; })) << "the watcher never waited for the stop";
    {
        sgcl_test::RefusedStart refused;   // the workers stopped after the watcher's step: it waits in its select
        auto ended = c.wait();
        EXPECT_TRUE(ended) << ended.error().message();
        EXPECT_GE(sgcl_test::refused_starts.load(), 1) << "the end woke nobody: the case was not reached";
        EXPECT_EQ(state->holds.load(), 1) << "the watcher ran with the workers stopped";
    }
    (void)sgcl::async::scheduler::workers();   // the next start: the queued watcher runs and lets go of its wait
    EXPECT_TRUE(test_wait::eventually([&] { return state->holds.load() == 0; })) << "the watcher was never woken";
    sgcl::async::scheduler::stop();
}

// start() where the workers cannot start (DESIGN 1130): the child made, its
// copying tasks and the stop's watcher are started in a loop, and the first
// start threw std::system_error (rule 5 of async), which left the copiers
// after it never started, their pipes' ends to the collector and no watcher
// of the stop. Now the start goes on to its end and throws the first error
// after it: every task queued for the workers' next start, and wait() ends
// with every stream copied
TEST_F(IoExec_Tests, AStartWhereTheWorkersCannotStartStartsEveryTask) {
    stop_source parent;
    stop_source child(parent.token());   // a child's state counts the waits on it (StopState::holds)
    const auto& state = sgcl::async::detail::StopAccess::state(child);
    io::command c("sh", "-c", "echo out; echo err >&2");
    buffer out;
    buffer err;
    c.out = out;   // a pipe and a copying task each
    c.err = err;
    c.stop = child.token();
    int threw = 0;
    {
        sgcl_test::RefusedStart refused;
        try {
            (void)c.start();
        } catch (const std::system_error&) {
            ++threw;   // rule 5 of async: the start done all the same, its first refused start thrown after it
        }
        EXPECT_GE(sgcl_test::refused_starts.load(), 1) << "the start started nothing: the case was not reached";
    }
    EXPECT_EQ(threw, 1);
    ASSERT_TRUE(c.process) << "the child was not made";
    (void)sgcl::async::scheduler::workers();
    EXPECT_TRUE(test_wait::eventually([&] { return state->holds.load() == 1; })) << "the stop's watcher was never started";
    auto ended = c.wait();
    EXPECT_TRUE(ended) << ended.error().message();
    EXPECT_EQ(out.text(), "out\n");
    EXPECT_EQ(err.text(), "err\n") << "a stream whose copier the start skipped was never copied";
    sgcl::async::scheduler::stop();
}
