//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// sim::explore in worker processes (DESIGN 531, 609): this program again,
// SGCL_SIM_WORKER=<scenario> in its environment, its seeds over a pipe.
// The same seeds in three processes give what they give in this one (the
// steps of every seed summed: the cross-process determinism), and a failing
// scenario fails at the same seed with the same signature, replayed and
// shrunk in fresh processes. A program of its own, since main must call
// sim::init first (ctest tests_sim_workers; 0 when every check holds).
//
// The explorer's waits for its workers are parked (RULES 3.15a, DESIGN 598,
// 905): a worker held at one of three points (before it reads its options,
// in a seed's run, in a replay's run) keeps the explorer in one of its three
// polls (the write of a line into a full pipe, the main loop over the busy
// workers, the read of a replay's answer). Right before the wait the
// explorer's thread, through the library's test hook, leaves the only
// pointer to an object 64 KB below its frame (made then: an object made
// earlier, while the explorer started its workers, dies in a cycle that
// sampled the thread's stack above it), and the collections take the
// object while the worker is held. On the old code (with the hook alone)
// the polls were not parked, every touched page of the thread's stack was
// read, and the word kept the object until the 30 s net.
//
// A worker's own waits for its parent are parked too (the read of its next
// line, the write of its answer): after its first seed's answer the worker,
// through its own test hook, leaves the only pointer to an object 64 KB
// below its loop and waits for its next line, which the explorer holds back
// at its poll while the gate exists; a thread of the worker collects until
// the object goes (30 s only ends a hung run) and says in a file of the hold
// directory whether it went. On the old code the read was not parked and the
// object was kept until the net.
#include <sgcl/async.h>
#include <sgcl/core.h>
#include <sgcl/sim.h>
#include <tests/common/temp_dir.h>
#include <src/sim/explore_test.h>   // explore_wait_test_hook

#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fcntl.h>
#include <string>
#include <thread>
#include <unistd.h>

using namespace sgcl;
using namespace std::chrono_literals;

namespace {
    async::task<> steady(sim::world w) {
        tracked_ptr order = make_tracked<vector<int>>();
        async::wait_group wg;
        auto rnd = w.random();
        for (int i : range(5)) {
            wg.add(1);
            async::go([order, wg, i, d = rnd.next_int(0, 5)]() -> async::task<> {
                co_await async::sleep(duration(std::chrono::milliseconds(d)));
                order->push_back(i);
                wg.done();
            });
        }
        co_await wg;
        w.check(order->size() == 5, "every task ran");
        w.sometimes(order->front() == 4, "the last started ran first");
    }

    async::task<> fails_at_some_seed(sim::world w) {
        auto rnd = w.random();
        co_await async::sleep(1ms);
        w.check(rnd.next_int(0, 17) != 3, "drew the three");
    }

    // A scenario whose trace depends on what ran before it in the process:
    // the second run of a seed differs from the first
    int earlier_runs = 0;

    async::task<> remembers(sim::world) {
        co_await async::sleep(std::chrono::milliseconds(1 + earlier_runs++));
    }

    // The hold of a worker process: SGCL_TEST_HOLD_DIR names a directory,
    // SGCL_TEST_HOLD_AT the point ("start", "run", "replay"). A held process
    // says it is there by a file arrived-<pid> and waits while the file
    // `gate` exists (the explorer's parent removes it). Plain system calls
    // only: it runs before sim::init or inside a seed's run
    std::string hold_dir() {
        const char* d = std::getenv("SGCL_TEST_HOLD_DIR");
        return d ? d : "";
    }

    bool hold_at(const char* point) {
        const char* at = std::getenv("SGCL_TEST_HOLD_AT");
        return at && std::strcmp(at, point) == 0 && !hold_dir().empty();
    }

    void hold() {
        const std::string dir = hold_dir();
        const std::string arrived = dir + "/arrived-" + std::to_string(::getpid());
        const int fd = ::open(arrived.c_str(), O_WRONLY | O_CREAT | O_CLOEXEC, 0600);
        if (fd >= 0) {
            ::close(fd);
        }
        const std::string gate = dir + "/gate";
        const auto net = std::chrono::steady_clock::now() + std::chrono::seconds(60);
        while (::access(gate.c_str(), F_OK) == 0 && std::chrono::steady_clock::now() < net) {
            ::usleep(1000);
        }
    }

    // The process that ran the scenario first: the one whose pid the file
    // `first` holds (made by the first, O_EXCL)
    bool first_process() {
        const std::string first = hold_dir() + "/first";
        const std::string me = std::to_string(::getpid());
        const int fd = ::open(first.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
        if (fd >= 0) {
            (void)!::write(fd, me.data(), me.size());
            ::close(fd);
            return true;
        }
        char buf[32] = {};
        const int r = ::open(first.c_str(), O_RDONLY | O_CLOEXEC);
        if (r >= 0) {
            (void)!::read(r, buf, sizeof buf - 1);
            ::close(r);
        }
        return me == buf;
    }

    // "run": held in the seed's run; "replay": fails at once in the first
    // process and is held in every other (the replay's fresh process)
    async::task<> held(sim::world w) {
        if (hold_at("run")) {
            hold();
        }
        if (hold_at("replay")) {
            if (!first_process()) {
                hold();
            }
            w.check(false, "held to fail");
        }
        co_return;
    }

    sim::scenario held_scenario("held for the parked waits", held);

    sim::scenario steady_scenario("steady", steady);
    sim::scenario remembering_scenario("remembers earlier runs", remembers);
    sim::scenario failing_scenario("fails at some seed", fails_at_some_seed);

    int failures = 0;

    void expect(bool ok, const char* what) {
        if (!ok) {
            std::fprintf(stderr, "tests_sim_workers: FAILED: %s\n", what);
            ++failures;
        }
    }

    struct Deep {
        explicit Deep(int v) noexcept
        : value(v) {
        }
        ~Deep() {
            gone[value].store(true);
        }
        int value;
        inline static std::atomic<bool> gone[4] = {};
    };

    // The deepest of 64 frames of 1 KB each makes the object and keeps its
    // address in a word of its own frame; the tracked_ptr goes, the word
    // stays, 64 KB below the caller (tests/io/parked_calls.cpp's)
    [[gnu::noinline]] void leave_deep(int level, int tag) {
        volatile unsigned char room[1024];
        room[0] = (unsigned char)level;
        if (level > 0) {
            leave_deep(level - 1, tag);
        } else {
            tracked_ptr<Deep> p = make_tracked<Deep>(tag);
            volatile uintptr_t word = reinterpret_cast<uintptr_t>(p.get());
            (void)word;
        }
        (void)room[0];
    }

    // The hook's one call at the wait it is set for: the deep word left there
    std::atomic<int> deep_site = -1;
    std::atomic<int> deep_tag = 0;
    std::atomic<bool> deep_left = false;

    void leave_deep_at(int site) {
        if (site != deep_site.load() || deep_left.load()) {
            return;
        }
        leave_deep(64, deep_tag.load());
        deep_left = true;
    }

    // A file arrived-* in dir: a worker is held (30 s only ends a hung run)
    bool arrived(const std::string& dir) {
        const auto net = std::chrono::steady_clock::now() + std::chrono::seconds(30);
        while (std::chrono::steady_clock::now() < net) {
            std::error_code ec;
            for (auto& e : std::filesystem::directory_iterator(dir, ec)) {
                if (e.path().filename().string().rfind("arrived-", 0) == 0) {
                    return true;
                }
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        return false;
    }

    // One parked wait: the explorer on a thread of its own, the only
    // pointer to Deep `tag` 64 KB below it, a worker held at `at`; full
    // collections, each waited for, until the object goes (30 s only ends a
    // hung run), then the worker let go and the explorer joined
    void parked_wait(const char* at, int site, int tag, const sim::explore_options& e, const char* what, bool passes) {
        Deep::gone[tag] = false;
        deep_left = false;
        deep_tag = tag;
        deep_site = site;
        sim::detail::explore_wait_test_hook.store(&leave_deep_at);
        auto dir = std::filesystem::path(sgcl_test::temp_root_str()) / ("sgcl-sim-parked-" + std::to_string(::getpid()) + "-" + at);
        std::error_code ec;
        std::filesystem::remove_all(dir, ec);
        std::filesystem::create_directories(dir, ec);
        if (std::FILE* g = std::fopen((dir / "gate").c_str(), "w")) {
            std::fclose(g);
        }
        ::setenv("SGCL_TEST_HOLD_DIR", dir.c_str(), 1);
        ::setenv("SGCL_TEST_HOLD_AT", at, 1);
        std::atomic<int> ended = 0;
        std::atomic<bool> passed = false;
        std::thread th([&] {
            passed = bool(sim::explore(held_scenario, e));
            ended = 1;
        });
        bool held_there = arrived(dir.string());
        const auto left_by = std::chrono::steady_clock::now() + std::chrono::seconds(30);
        while (held_there && !deep_left.load() && std::chrono::steady_clock::now() < left_by) {
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        held_there = held_there && deep_left.load();
        expect(held_there, "a worker held, the explorer at its wait");
        bool taken = false;
        const auto net = std::chrono::steady_clock::now() + std::chrono::seconds(30);
        while (held_there && !(taken = Deep::gone[tag].load()) && std::chrono::steady_clock::now() < net) {
            collector::clear_stack();
            collector::force_collect(true);
        }
        expect(taken && ended.load() == 0, what);
        std::filesystem::remove(dir / "gate", ec);
        th.join();
        sim::detail::explore_wait_test_hook.store(nullptr);
        deep_site = -1;
        expect(passed.load() == passes, passes ? "the held scenario passed" : "the held scenario failed, as it is made to");
        ::unsetenv("SGCL_TEST_HOLD_DIR");
        ::unsetenv("SGCL_TEST_HOLD_AT");
        std::filesystem::remove_all(dir, ec);
    }

    // The worker's side ("idle"): in a worker process, the hook before its
    // waits for its parent's next line, acting once, after the first answer:
    // the deep word left, then a thread of the worker's that collects until
    // the object goes or the net ends and writes "collected" or "kept" into
    // report-<pid> of the hold directory (a name of its own first, renamed:
    // the parent never reads half of it). Plain system calls and data only
    constexpr int idle_tag = 3;

    void report_idle() {
        bool gone = false;
        const auto net = std::chrono::steady_clock::now() + std::chrono::seconds(30);
        while (!(gone = Deep::gone[idle_tag].load()) && std::chrono::steady_clock::now() < net) {
            collector::clear_stack();
            collector::force_collect(true);
        }
        const std::string dir = hold_dir();
        const std::string pid = std::to_string(::getpid());
        const std::string part = dir + "/part-" + pid;
        const char* text = gone ? "collected" : "kept";
        const int fd = ::open(part.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
        if (fd >= 0) {
            (void)!::write(fd, text, std::strlen(text));
            ::close(fd);
            (void)std::rename(part.c_str(), (dir + "/report-" + pid).c_str());
        }
    }

    void leave_deep_idle(int answered) {
        if (answered != 1 || deep_left.load()) {
            return;
        }
        leave_deep(64, idle_tag);
        deep_left = true;
        std::thread(report_idle).detach();
    }

    // In the explorer: its poll over the busy workers waits while the gate
    // exists, so the worker that answered gets no next line (60 s only ends
    // a hung run)
    void hold_explorer(int site) {
        if (site != 2) {
            return;
        }
        const std::string gate = hold_dir() + "/gate";
        const auto net = std::chrono::steady_clock::now() + std::chrono::seconds(60);
        while (::access(gate.c_str(), F_OK) == 0 && std::chrono::steady_clock::now() < net) {
            ::usleep(1000);
        }
    }

    // The report of a worker of dir: its text, empty when none came (60 s:
    // the worker's net of 30 s and its start)
    std::string idle_report(const std::string& dir) {
        const auto net = std::chrono::steady_clock::now() + std::chrono::seconds(60);
        while (std::chrono::steady_clock::now() < net) {
            std::error_code ec;
            for (auto& e : std::filesystem::directory_iterator(dir, ec)) {
                if (e.path().filename().string().rfind("report-", 0) == 0) {
                    char buf[32] = {};
                    const int fd = ::open(e.path().c_str(), O_RDONLY | O_CLOEXEC);
                    if (fd >= 0) {
                        (void)!::read(fd, buf, sizeof buf - 1);
                        ::close(fd);
                    }
                    return buf;
                }
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        return {};
    }

    // A worker's parked wait for its next line: the explorer on a thread of
    // its own, held at its poll; the worker's report read, then the gate
    // removed and the explorer joined
    void worker_parked_wait(const sim::options& run) {
        sim::detail::explore_wait_test_hook.store(&hold_explorer);
        auto dir = std::filesystem::path(sgcl_test::temp_root_str()) / ("sgcl-sim-parked-" + std::to_string(::getpid()) + "-idle");
        std::error_code ec;
        std::filesystem::remove_all(dir, ec);
        std::filesystem::create_directories(dir, ec);
        if (std::FILE* g = std::fopen((dir / "gate").c_str(), "w")) {
            std::fclose(g);
        }
        ::setenv("SGCL_TEST_HOLD_DIR", dir.c_str(), 1);
        ::setenv("SGCL_TEST_HOLD_AT", "idle", 1);
        std::atomic<bool> passed = false;
        std::thread th([&] {
            passed = bool(sim::explore(held_scenario, {.seeds = 1, .workers = 2, .run = run}));
        });
        const std::string report = idle_report(dir.string());
        expect(!report.empty(), "a worker's report of its wait for its next line");
        expect(report == "collected", "a worker's read of its next line kept nothing from below");
        std::filesystem::remove(dir / "gate", ec);
        th.join();
        sim::detail::explore_wait_test_hook.store(nullptr);
        expect(passed.load(), "the scenario of the worker's wait passed");
        ::unsetenv("SGCL_TEST_HOLD_DIR");
        ::unsetenv("SGCL_TEST_HOLD_AT");
        std::filesystem::remove_all(dir, ec);
    }

    // rules-lint: ok the program's driver of its cases: failures counts failed checks, not objects
    void parked_waits(const sim::options& base) {
        sim::options run = base;
        run.step_wall_limit = duration(std::chrono::seconds(120));   // a held run is no stuck step
        parked_wait("run", 2, 0, {.seeds = 1, .workers = 2, .run = run}, "the explorer's poll over its busy workers kept nothing from below", true);
        parked_wait("replay", 1, 1, {.seeds = 1, .workers = 2, .run = run}, "the explorer's read of a replay's answer kept nothing from below", false);
        // an options line past what a pipe holds (64 KB), its reader held
        // before it reads: the write waits for room. The worker then reads
        // the whole line (about 150 KB) and runs the seed: a worker that cut
        // its lines at 64 KB refused the options, and no worker started
        sim::options wide = run;
        for (int i = 0; i < 4000; ++i) {
            wide.allow.push_back(string("never-a-fault-" + std::to_string(i)));
        }
        parked_wait("start", 0, 2, {.seeds = 1, .workers = 2, .run = wide}, "the explorer's write into a full pipe kept nothing from below", true);
        worker_parked_wait(run);
    }
}

int main(int argc, char** argv) {
    if (std::getenv("SGCL_SIM_WORKER") && hold_at("start")) {
        hold();   // before the options are read: the explorer's write of them waits
    }
    if (std::getenv("SGCL_SIM_WORKER") && hold_at("idle")) {
        sim::detail::explore_worker_test_hook.store(&leave_deep_idle);
    }
    sim::init(argc, argv);   // a worker process runs its seeds here and ends
    sim::options base{.trace_dir = string(sgcl_test::temp_root_str())};
    parked_waits(base);
    auto one = sim::explore(steady_scenario, {.seeds = 60, .workers = 1, .run = base});
    auto three = sim::explore(steady_scenario, {.seeds = 60, .workers = 3, .run = base});
    expect(one && three, "the steady scenario passes in one process and in three");
    if (one && three) {
        expect(one->seeds == 60 && three->seeds == 60, "sixty seeds each way");
        expect(one->steps == three->steps, "the same steps in processes as in one");
        expect(one->never_reached.size() == three->never_reached.size(), "the same properties reached");
    }
    auto here = sim::explore(failing_scenario, {.seeds = 200, .workers = 1, .run = base});
    auto there = sim::explore(failing_scenario, {.seeds = 200, .workers = 3, .run = base});
    expect(!here && !there, "the failing scenario fails both ways");
    if (!here && !there) {
        expect(here.error().seed() == there.error().seed(), "at the same first seed");
        expect(here.error().signature() == there.error().signature(), "with the same signature");
        expect(there.error().scenario() == string("fails at some seed"), "the scenario's name in the failure");
        std::fprintf(stderr, "tests_sim_workers: %s\n", there.error().message().c_str());
        // the replay line: the worker processes' hash key, none in one process
        const std::string far(there.error().message().as_string_view());
        const std::string near(here.error().message().as_string_view());
        expect(far.find("replay: SGCL_HASH_SEED=0x73676c2d73696d SGCL_SIM_SEED=") != std::string::npos, "the workers' key in the replay line");
        expect(std::getenv("SGCL_HASH_SEED") || near.find("replay: SGCL_SIM_SEED=") != std::string::npos, "no key in one process's replay line");
    }
    // the first seed run twice in a worker as in one process: a trace that
    // differs from run to run is found either way
    auto twice_here = sim::explore(remembering_scenario, {.seeds = 3, .workers = 1, .run = base});
    auto twice_there = sim::explore(remembering_scenario, {.seeds = 3, .workers = 3, .run = base});
    expect(!twice_here && twice_here.error().kind() == sim::failure_kind::nondeterminism, "nondeterminism found in one process");
    expect(!twice_there && twice_there.error().kind() == sim::failure_kind::nondeterminism, "nondeterminism found in worker processes");
    std::fprintf(stderr, "tests_sim_workers: %d failures\n", failures);
    return failures == 0 ? 0 : 1;
}
