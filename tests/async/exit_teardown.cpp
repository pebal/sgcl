//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The end of a program with the async runtime busy (DESIGN 478): each case
// of exit/exit_cases.cpp as a child, 20 runs each. The runtime's singletons
// (the scheduler, the reactor, the timers, the blocking pool) are statics
// destroyed at exit in the reverse order of their construction; a task
// parked in the reactor when main returned was woken by the reactor's
// destructor and locked its destroyed mutex (a TLS listener's loop, almost
// every run), a reactor made by a worker during the exit died after the
// scheduler and locked the scheduler's, and a timer or a blocking job from a
// static's destructor after them locked theirs: "mutex lock failed:
// Invalid argument" out of a noexcept destructor, std::terminate.
#include <tests/types.h>
#include <tests/common/temp_dir.h>
#include <tests/helper_path.h>

#include <chrono>
#include <csignal>
#include <fcntl.h>
#include <optional>
#include <poll.h>
#include <spawn.h>
#include <string>
#include <sys/wait.h>
#include <unistd.h>

extern char** environ;

namespace {
    struct ExitRun {
        bool clean = false;   // ended by itself with 0
        std::string how;      // otherwise: a signal, a status, a hang
        std::string err;      // what it wrote to stderr
    };

    // The child with stdout to /dev/null and stderr into a pipe, read
    // until it closes; killed after 30 s. `dir`: a second argument, the
    // directory a case works in
    ExitRun run_child(const char* program, const char* argument, const std::string& dir = {}) {
        ExitRun run;
        int pipe_fd[2];
        if (::pipe(pipe_fd) != 0) {
            run.how = "pipe";
            return run;
        }
        posix_spawn_file_actions_t actions;
        posix_spawn_file_actions_init(&actions);
        posix_spawn_file_actions_addopen(&actions, 1, "/dev/null", O_WRONLY, 0);
        posix_spawn_file_actions_adddup2(&actions, pipe_fd[1], 2);
        posix_spawn_file_actions_addclose(&actions, pipe_fd[0]);
        posix_spawn_file_actions_addclose(&actions, pipe_fd[1]);
        std::string path(program);
        std::string arg(argument);
        std::string second(dir);
        char* argv[] = {path.data(), arg.data(), second.empty() ? nullptr : second.data(), nullptr};
        pid_t pid = 0;
        const int spawned = ::posix_spawn(&pid, path.c_str(), &actions, nullptr, argv, environ);
        posix_spawn_file_actions_destroy(&actions);
        ::close(pipe_fd[1]);
        if (spawned != 0) {
            ::close(pipe_fd[0]);
            run.how = "posix_spawn: " + std::to_string(spawned);
            return run;
        }
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(30);
        bool killed = false;
        char buf[4096];
        for (;;) {
            pollfd p{pipe_fd[0], POLLIN, 0};
            if (::poll(&p, 1, 100) > 0) {
                const ssize_t n = ::read(pipe_fd[0], buf, sizeof buf);
                if (n <= 0) {
                    break;
                }
                run.err.append(buf, size_t(n));
            } else if (std::chrono::steady_clock::now() > deadline) {
                ::kill(pid, SIGKILL);
                killed = true;
                break;
            }
        }
        ::close(pipe_fd[0]);
        int status = 0;
        ::waitpid(pid, &status, 0);
        if (killed) {
            run.how = "hung, killed";
        } else if (WIFSIGNALED(status)) {
            run.how = "signal " + std::to_string(WTERMSIG(status));
        } else if (WEXITSTATUS(status) != 0) {
            run.how = "exit " + std::to_string(WEXITSTATUS(status));
        } else {
            run.clean = true;
        }
        return run;
    }

    // Runs of a case that did not end cleanly, with stderr free of the
    // failures of a destroyed mutex and of std::terminate, and with the
    // line the case must write (empty: none). `in_dir`: each run given a
    // directory of its own, removed after it
    void expect_clean_exits(const char* which, const char* line, bool in_dir = false) {
        constexpr int Runs = 20;
        int failed = 0;
        int ran = 0;
        std::string first;
        for (int i = 0; i < Runs; ++i) {
            ++ran;
            std::optional<sgcl_test::TempDir> dir;
            if (in_dir) {
                dir.emplace("sgcl-exit");
            }
            const ExitRun run = run_child(helper_path(SGCL_ASYNC_EXIT_CASES), which, dir ? dir->path().string() : std::string());
            bool ok = run.clean && run.err.find("mutex lock failed") == std::string::npos && run.err.find("terminating") == std::string::npos;
            if (*line) {
                ok = ok && run.err.find(line) != std::string::npos;
            }
            if (!ok) {
                ++failed;
                if (first.empty()) {
                    first = "run " + std::to_string(i) + " (" + (run.how.empty() ? "clean exit" : run.how) + "):\n" + run.err;
                }
                if (run.how == "hung, killed") {
                    break;   // a hang costs the 30 s cap a run: the first one is the finding
                }
            }
        }
        EXPECT_EQ(failed, 0) << which << ": " << failed << " of " << ran << " runs failed; the first:\n" << first;
    }
}

TEST(AsyncExit_Tests, AcceptLoopParkedAtExit) {
    expect_clean_exits("tcp_accept_loop", "");
}

TEST(AsyncExit_Tests, AcceptParkedAtExit) {
    expect_clean_exits("tcp_accept_once", "");
}

TEST(AsyncExit_Tests, TlsListenerAtExit) {
    expect_clean_exits("tls_listen", "");
}

TEST(AsyncExit_Tests, TlsListenerParkedAtExit) {
    expect_clean_exits("tls_listen_wait", "");
}

TEST(AsyncExit_Tests, HttpServeAtExit) {
    expect_clean_exits("http_serve", "");
}

TEST(AsyncExit_Tests, HttpsServeAtExit) {
    expect_clean_exits("https_serve", "");
}

TEST(AsyncExit_Tests, TimerAfterTeardown) {
    expect_clean_exits("timer_after_teardown", "timer after teardown: done\n");
}

// A delay queue in static storage armed after the runtime's end (DESIGN
// 1090, re-review 2): its timer was pushed into the destroyed timers'
// shards ("mutex lock failed: Invalid argument" out of the destructor,
// std::terminate), never armed now
TEST(AsyncExit_Tests, DelayQueueAfterTeardown) {
    expect_clean_exits("delay_queue_after_teardown", "delay queue after teardown: 7\n");
}

// The same with the queue's timer armed during main and moved earlier from
// the destructor: the move locked the destroyed shard's mutex
TEST(AsyncExit_Tests, DelayQueueEarlierAfterTeardown) {
    expect_clean_exits("delay_queue_earlier_after_teardown", "delay queue after teardown: 7\n");
}

// A thread's blocking receive of that queue from the same destructor
// (DESIGN 1092): no timer fires any more and nothing closes the queue, so a
// receive that finds nothing due answers as a closed queue's (the elements
// due now, then nullopt), the queue left open with what it holds. Before
// it, the receive parked for ever (the harness's 30 s cap)
TEST(AsyncExit_Tests, DelayReceiveOfALaterElementAfterTeardown) {
    expect_clean_exits("delay_receive_later", "delay receive after teardown: -1\ndelay queue closed 0, size 1\n");
}

TEST(AsyncExit_Tests, DelayReceiveOfAnEmptyQueueAfterTeardown) {
    expect_clean_exits("delay_receive_empty", "delay receive after teardown: -1\ndelay queue closed 0, size 0\n");
}

TEST(AsyncExit_Tests, DelayReceiveOfADueAndALaterElementAfterTeardown) {
    expect_clean_exits("delay_receive_due_and_later",
                       "delay receive after teardown: 7\ndelay receive after teardown: -1\ndelay queue closed 0, size 1\n");
}

// A thread's select of that queue from the same destructor (DESIGN 1092):
// the first delay queue's case is served as a closed queue's (nullopt), the
// queues left open; a channel's case keeps waiting as during main, so with a
// channel first the queue's case is still the one served. Before it, the
// select parked for ever (the harness's 30 s cap)
TEST(AsyncExit_Tests, DelaySelectOfTwoQueuesAfterTeardown) {
    expect_clean_exits("delay_select_queues", "delay select after teardown: case 0 got -1\ndelay queues closed 0 0, size 1 0\n");
}

TEST(AsyncExit_Tests, DelaySelectOfAChannelAndAQueueAfterTeardown) {
    expect_clean_exits("delay_select_queue_channel", "delay select after teardown: case 1 got -1\ndelay queues closed 0 0, size 1 0\n");
}

TEST(AsyncExit_Tests, BlockingJobAfterTeardown) {
    expect_clean_exits("blocking_after_teardown", "blocking after teardown: 7\n");
}

// A watch whose task is woken after the end has begun (DESIGN 1626): the
// reactor ends every wait begun then at once with nothing, which the task
// took for a wake by its pipe, waiting again for ever and holding the
// exit's join of the workers (the harness's 30 s cap). It now ends as at its
// stop. The case wakes the task by taking its full channel's events once the
// end has begun, so the old code hangs in every run, not by luck
TEST(AsyncExit_Tests, WatchAwakeAtExit) {
    expect_clean_exits("watch_awake", "", true);
}

// A task reading a follower at the end of its file, woken by an append made
// after the end has begun: its next wait (the file's note armed again) was
// set at once, for ever. It now reads what came and then ends with 0, as at
// the stop
TEST(AsyncExit_Tests, FollowAwakeAtExit) {
    expect_clean_exits("follow_awake", "", true);
}

// A thread's reads of a follower from a static's destructor after the
// runtime's end: the bytes appended during main, then the end of the file,
// where the read waited again at once for ever (its note set in the call,
// its poll's timer ended at once); now 0, the end, as at the stop
TEST(AsyncExit_Tests, FollowReadAfterTeardown) {
    expect_clean_exits("follow_read_after_teardown", "follow read after teardown: 3 0\n", true);
}
