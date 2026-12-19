//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// sim::machine (DESIGN 531, 609): a host of the run's network, a disk of
// its own and an environment, which the tasks of run() and the tasks they
// start see; a crash that stops every task of the machine for good, with
// the network and the disk as the crash's kind says; a restart; signals;
// its accounts, which io's functions of users and groups, the ids, the home
// and the owner of the files it makes answer in a run (DESIGN 1585).
#include <tests/types.h>
#include <sgcl/async.h>
#include <sgcl/io.h>
#include <sgcl/net.h>
#include <sgcl/sim.h>
#include <tests/sim/sim_test.h>
#include <src/io/user_test.h>
#include <src/net/detail/sockaddr.h>

#include <atomic>
#include <chrono>
#include <csignal>
#include <cstdlib>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <unistd.h>

namespace {
    using namespace std::chrono_literals;
    using sim_test::plain;
    using sim_test::quiet;
    using sim_test::with_dir;

    async::task<> echo(net::listener l) {
        for (;;) {
            auto c = co_await l.async_accept();
            if (!c) {
                co_return;
            }
            async::go([c = *c]() -> async::task<> {
                for (;;) {
                    auto line = co_await c.async_read_line();
                    if (!line || !*line) {
                        co_return;
                    }
                    (void)co_await c.async_write(**line + "\n");
                }
            });
        }
    }

    async::task<string> ask(string address, string text) {
        auto c = co_await net::tcp::async_connect(address);
        if (!c) {
            co_return string("connect: ") + c.error().message();
        }
        (void)co_await c->async_write(text + "\n");
        auto line = co_await c->async_read_line();
        if (!line || !*line) {
            co_return string("no reply");
        }
        co_return **line;
    }

    async::task<optional<string>> env_of(string name) {
        co_return io::getenv(name);
    }

    // The tasks a machine runs: functions with parameters, never a lambda
    // with captures called at once (its closure dies at the semicolon)
    async::task<> tick_forever(tracked_ptr<int> ticks) {
        for (;;) {
            co_await async::sleep(10ms);
            ++*ticks;
        }
    }

    async::task<> tick_once(tracked_ptr<int> ticks) {
        ++*ticks;
        co_return;
    }

    async::task<> wait_for_term(tracked_ptr<int> got) {
        auto sig = async::signals({SIGTERM});
        auto n = co_await sig.receive();
        *got = n ? *n : -1;
    }

    async::task<string> host_name() {
        auto h = io::hostname();
        co_return h ? *h : string("?");
    }

    // On a machine whose environment holds SGCL_SIM_PORT=9090 and
    // SGCL_SIM_SPAN=1m: what of io's environment answers otherwise than
    // the real process would, "" when nothing (DESIGN 909, 1512)
    async::task<string> environment_answers() {
        using namespace std::chrono_literals;
        std::string wrong;
        auto expect = [&wrong](bool ok, const char* what) {
            if (!ok) {
                wrong += what;
                wrong += "; ";
            }
        };
        // every form of env reads the machine's variable
        expect(io::env("SGCL_SIM_PORT", 8080) == 9090, "env<int> read the process's environment");
        expect(io::env("SGCL_SIM_SPAN", 5s) == duration(1min), "env of a duration read the process's environment");
        expect(io::env("SGCL_SIM_PORT", string("none")) == string("9090"), "env's text form");
        // a name no variable can have: refused before the machine's map
        const std::string_view cut("SGCL_SIM_PORT\0X", 15);
        for (std::string_view name : {cut, std::string_view("SGCL_SIM_PORT=X"), std::string_view()}) {
            expect(!io::getenv(name), "getenv of a name no variable can have");
            expect(io::env(name, 1) == 1 && io::env(name, string("fb")) == string("fb"), "env of a name no variable can have");
            auto s = io::setenv(name, "x");
            expect(!s && s.error().code() == std::errc::invalid_argument, "setenv of a name no variable can have");
            auto u = io::unsetenv(name);
            expect(!u && u.error().code() == std::errc::invalid_argument, "unsetenv of a name no variable can have");
        }
        auto v = io::setenv("SGCL_SIM_PORT", std::string_view("12\0" "34", 5));
        expect(!v && v.error().code() == std::errc::invalid_argument, "setenv of a value with a NUL");
        auto port = io::getenv("SGCL_SIM_PORT");
        expect(port && *port == string("9090"), "the machine's variable changed by a refused call");
        auto keys = io::getenv(cut);
        expect(!keys, "a cut name stored in the machine's map");
        co_return string(wrong);
    }
}

TEST(SimMachines_Tests, MachinesAreHostsOfTheNetwork) {
    auto r = sim::run(1, [](sim::world w) -> async::task<> {
        auto main = w.main_machine();
        w.check(main.name() == string("main"), "the main machine's name");
        w.check(main.host().address() == net::ip_address("10.0.0.1"), "its address");
        auto db = w.add_machine("db");
        w.check(db.host().address() == net::ip_address("10.0.0.2"), "the next address");
        auto web = w.add_machine("web", sim::machine_options{.address = net::ip_address("10.0.9.9")});
        w.check(web.host().address() == net::ip_address("10.0.9.9"), "an address given");
        w.check(db != web && db == db, "machines compare as handles");
        w.check(bool(db) && !bool(sim::machine()), "an empty handle");
        bool refused = false;
        try {
            (void)w.add_machine("db");
        } catch (const std::invalid_argument&) {
            refused = true;
        }
        w.check(refused, "a name taken");
        auto l = co_await db.run(net::tcp::async_listen(":7"));
        w.check(bool(l), "a listen on the machine");
        async::go(db.run(echo(*l)));
        auto reply = co_await web.run(ask("db:7", "hello"));
        w.check(reply == string("hello"), "an echo across the network: " + reply);
    }, quiet());
    EXPECT_TRUE(r) << r.error().message();
}

TEST(SimMachines_Tests, EachMachineItsOwnDiskEnvironmentAndName) {
    auto r = sim::run(1, [](sim::world w) -> async::task<> {
        auto a = w.add_machine("a", sim::machine_options{.environment = {{string("ROLE"), string("primary")}}, .hostname = string("a.internal")});
        auto b = w.add_machine("b");
        co_await a.run([]() -> async::task<> {
            (void)co_await io::async_write_file("/state", string("on a"));
        }());
        auto on_b = co_await b.run([]() -> async::task<bool> {
            co_return io::exists("/state");
        }());
        w.check(!on_b, "b's disk is b's");
        auto on_a = co_await a.run([]() -> async::task<string> {
            auto t = co_await io::async_read_text("/state");
            co_return t ? *t : string("none");
        }());
        w.check(on_a == string("on a"), "a's disk is a's");
        auto role = co_await a.run(env_of("ROLE"));
        w.check(role && *role == string("primary"), "a's environment");
        auto none = co_await b.run(env_of("ROLE"));
        w.check(!none, "b's environment has no ROLE");
        w.check(co_await a.run(host_name()) == string("a.internal"), "a's hostname");
        w.check(co_await b.run(host_name()) == string("b"), "b's hostname is its name");
        w.check(a.disk().get_statistics().files == 1, "the disk's handle is the machine's");
    }, quiet());
    EXPECT_TRUE(r) << r.error().message();
}

// The machine's environment through every form of env, and the names no
// variable can have refused as the real process refuses them, before the
// machine's map is touched. On the old code env<int> and env of a duration
// read the process's environment (8080, 5s), and setenv and unsetenv of
// such a name succeeded, storing it in the map (DESIGN 909, 1512)
TEST(SimMachines_Tests, TheEnvironmentAnswersAsTheProcesssDoes) {
    ASSERT_EQ(::getenv("SGCL_SIM_PORT"), nullptr);   // the process holds none: a read of it gives the fallback
    auto r = sim::run(1, [](sim::world w) -> async::task<> {
        auto m = w.add_machine("m", sim::machine_options{.environment = {{string("SGCL_SIM_PORT"), string("9090")}, {string("SGCL_SIM_SPAN"), string("1m")}}});
        const string wrong = co_await m.run(environment_answers());
        w.check(wrong.empty(), "the environment: " + wrong);
    }, quiet());
    EXPECT_TRUE(r) << r.error().message();
    EXPECT_EQ(::getenv("SGCL_SIM_PORT"), nullptr);
}

TEST(SimMachines_Tests, ACrashStopsEveryTaskOfTheMachineForGood) {
    tracked_ptr ticks = make_tracked<int>(0);
    auto r = sim::run(1, [ticks](sim::world w) -> async::task<> {
        auto m = w.add_machine("worker");
        async::go(m.run(tick_forever(ticks)));
        co_await async::sleep(55ms);
        w.check(*ticks == 5, "five ticks before the crash");
        w.check(m.is_up(), "up");
        m.crash(io::crash_kind::process);
        w.check(!m.is_up(), "down after a crash");
        co_await async::sleep(1s);
        w.check(*ticks == 5, "no tick after the crash");
        m.restart();
        w.check(m.is_up(), "up again");
        co_await async::sleep(1s);
        w.check(*ticks == 5, "a restart starts nothing by itself");
        async::go(m.run(tick_once(ticks)));
        co_await async::sleep(1ms);
        w.check(*ticks == 6, "a task started anew runs");
    }, quiet());
    EXPECT_TRUE(r) << r.error().message();
}

TEST(SimMachines_Tests, APowerLossTakesTheUnsyncedWritesTheProcessCrashKeeps) {
    auto run_with = [](io::crash_kind k) {
        tracked_ptr kept = make_tracked<int>(0);
        int total = 0;
        for (uint64_t seed = 1; seed <= 30; ++seed) {
            auto r = sim::run(seed, [kept, k](sim::world w) -> async::task<> {
                auto m = w.add_machine("m");
                co_await m.run([]() -> async::task<> {
                    (void)co_await io::async_write_file("/unsynced", string("x"));
                }());
                m.crash(k);
                m.restart();
                const bool there = co_await m.run([]() -> async::task<bool> {
                    co_return io::exists("/unsynced");
                }());
                *kept += there;
            }, quiet());
            EXPECT_TRUE(r) << r.error().message();
            ++total;
        }
        return std::pair<int, int>(*kept, total);
    };
    auto [process_kept, process_total] = run_with(io::crash_kind::process);
    EXPECT_EQ(process_kept, process_total);
    auto [power_kept, power_total] = run_with(io::crash_kind::power);
    EXPECT_LT(power_kept, power_total);   // some power losses take the file's name
}

TEST(SimMachines_Tests, AConnectionToACrashedMachine) {
    auto r = sim::run(1, [](sim::world w) -> async::task<> {
        auto server = w.add_machine("server");
        auto l = co_await server.run(net::tcp::async_listen(":7"));
        w.check(bool(l), "listening");
        async::go(server.run(echo(*l)));
        w.check(co_await ask("server:7", "one") == string("one"), "before the crash");
        server.crash(io::crash_kind::process);
        auto after = co_await ask("server:7", "two");
        w.check(after.as_string_view().find("connect") == 0, "refused after a process crash: " + after);
    }, quiet());
    EXPECT_TRUE(r) << r.error().message();
}

TEST(SimMachines_Tests, ASignalToAMachine) {
    auto r = sim::run(1, [](sim::world w) -> async::task<> {
        auto m = w.add_machine("svc");
        tracked_ptr got = make_tracked<int>(0);
        async::go(m.run(wait_for_term(got)));
        co_await async::sleep(1ms);
        w.main_machine().signal(SIGTERM);   // the main machine registered nothing: nobody gets it
        co_await async::sleep(1ms);
        w.check(*got == 0, "a signal to another machine reaches nothing");
        m.signal(SIGTERM);
        co_await async::sleep(1ms);
        w.check(*got == SIGTERM, "the machine's channel got it");
    }, quiet());
    EXPECT_TRUE(r) << r.error().message();
}

TEST(SimMachines_Tests, AMachinesFaults) {
    sim::options all = with_dir(sim::options{.swarm = false, .site_activation = 1.0, .site_rate = 1.0});
    auto r = sim::run(1, [](sim::world w) -> async::task<> {
        auto quiet_one = w.add_machine("quiet");
        quiet_one.set_faults(fault::none);
        const bool there = co_await quiet_one.run([]() -> async::task<bool> {
            co_return buggify();
        }());
        w.check(!there, "no fault on a quiet machine");
        w.check(buggify(), "the main machine's points fire");
    }, all);
    EXPECT_TRUE(r) << r.error().message();
}

namespace {
    // A server that reports an accept's error and goes on, counting both
    async::task<> counting_server(net::listener l, tracked_ptr<int> accepted, tracked_ptr<int> aborted) {
        for (;;) {
            auto c = co_await l.async_accept();
            if (!c) {
                if (l.is_closed()) {
                    co_return;
                }
                ++*aborted;
                continue;
            }
            ++*accepted;
            async::go([c = *c]() -> async::task<> {
                auto line = co_await c.async_read_line();
                if (line && *line) {
                    (void)co_await c.async_write(**line + "\n");
                }
            });
        }
    }
}

TEST(SimMachines_Tests, AnAcceptErrorNeverTwiceInARow) {
    // accept_error at every accept (found by review after the world's
    // fuzzing: a server that goes on after an error spun for ever): an
    // aborted accept is followed by one that waits for a connection
    sim::options every = with_dir(sim::options{.faults = fault::accept_error, .swarm = false, .site_activation = 1.0, .site_rate = 1.0});
    tracked_ptr accepted = make_tracked<int>(0);
    tracked_ptr aborted = make_tracked<int>(0);
    auto r = sim::run(1, [accepted, aborted](sim::world w) -> async::task<> {
        auto server = w.add_machine("server");
        auto l = co_await server.run(net::tcp::async_listen(":7"));
        w.check(bool(l), "listening");
        async::go(server.run(counting_server(*l, accepted, aborted)));
        for (int i = 0; i < 3; ++i) {
            w.check(co_await ask("server:7", "hi") == string("hi"), "an echo");
        }
    }, every);
    ASSERT_TRUE(r) << r.error().message();
    EXPECT_EQ(*accepted, 3);
    EXPECT_LE(*aborted, 4);
    EXPECT_GE(*aborted, 3);
}

namespace {
    // --- the accounts (DESIGN 1585) -----------------------------------------

    // What io answers of the accounts on a machine, as plain fields
    struct Accounts {
        uint32_t uid = 99, euid = 99, gid = 99, egid = 99;
        string name, home, shell;               // current_user
        uint32_t current_uid = 99, current_gid = 99;
        string root_home, by_zero;              // lookup_user("root").home, lookup_user(0).name
        bool no_name = false, no_id = false;    // lookup_user("nobody"), lookup_user(4242): unknown_user
        bool nul_name = false;                  // lookup_user("ro\0ot"): unknown_user
        uint32_t own_group = 99;                // lookup_group(the first account's name)
        string group_zero;                      // lookup_group(0).name
        bool no_group = false;                  // lookup_group("wheel"): unknown_group
        vector<uint32_t> ids, root_ids;         // group_ids(), group_ids(root)
        string home_dir, user, logname, home_env;
        uint32_t home_owner = 99, home_group = 99, home_mode = 0;   // the first account's home on the disk
        uint32_t root_owner = 99, root_mode = 0;                    // root's home
        uint32_t above_owner = 99;                                  // the directory above the first account's home
        bool listed_home = false, listed_root = false;              // read_dir("/") names them
        uint32_t file_owner = 99, file_group = 99;                  // a file the task makes
        uint32_t dir_owner = 99, link_owner = 99;                   // a directory and a symlink it makes
        uint32_t slash_owner = 99, tmp_owner = 99;                  // what the disk had: / and /tmp
        uint32_t main_uid = 99;                                     // io::uid() on the run's main machine
        string home_unset;                                          // home_dir after unsetenv("HOME")
        string failure;
    };

    bool names(const expected<vector<io::directory_entry>, io::error>& list, std::string_view n) {
        if (!list) {
            return false;
        }
        for (const auto& e : *list) {
            if (e.name.as_string_view() == n) {
                return true;
            }
        }
        return false;
    }

    std::string parent_of(std::string_view path) {
        const size_t slash = path.rfind('/');
        return slash == 0 ? std::string("/") : std::string(path.substr(0, slash));
    }

    async::task<> read_accounts(tracked_ptr<Accounts> got, string root_home) {
        got->uid = io::uid();
        got->euid = io::euid();
        got->gid = io::gid();
        got->egid = io::egid();
        auto cu = io::current_user();
        if (!cu) {
            got->failure = string("current_user");
            co_return;
        }
        got->name = cu->name;
        got->home = cu->home;
        got->shell = cu->shell;
        got->current_uid = cu->uid;
        got->current_gid = cu->gid;
        auto root = io::lookup_user("root");
        got->root_home = root ? root->home : string();
        auto zero = io::lookup_user(0u);
        got->by_zero = zero ? zero->name : string();
        auto nobody = io::lookup_user("nobody");
        got->no_name = !nobody && nobody.error().code() == io::errc::unknown_user;
        auto unknown = io::lookup_user(4242u);
        got->no_id = !unknown && unknown.error().code() == io::errc::unknown_user;
        auto nul = io::lookup_user(std::string_view("ro\0ot", 5));
        got->nul_name = !nul && nul.error().code() == io::errc::unknown_user;
        auto own = io::lookup_group(cu->name.as_string_view());
        got->own_group = own ? own->gid : 99;
        auto g0 = io::lookup_group(0u);
        got->group_zero = g0 ? g0->name : string();
        auto wheel = io::lookup_group("wheel");
        got->no_group = !wheel && wheel.error().code() == io::errc::unknown_group;
        auto ids = io::group_ids();
        got->ids = ids ? *ids : vector<uint32_t>();
        if (zero) {
            auto r = io::group_ids(*zero);
            got->root_ids = r ? *r : vector<uint32_t>();
        }
        auto h = io::home_dir();
        got->home_dir = h ? *h : string();
        auto user = io::getenv("USER");
        got->user = user ? *user : string();
        auto logname = io::getenv("LOGNAME");
        got->logname = logname ? *logname : string();
        auto home_env = io::getenv("HOME");
        got->home_env = home_env ? *home_env : string();
        if (!cu->home.empty()) {
            if (auto i = io::stat(cu->home.as_string_view()); i && i->is_directory()) {
                got->home_owner = i->uid;
                got->home_group = i->gid;
                got->home_mode = static_cast<unsigned>(i->mode) & 07777u;
            }
            if (auto i = io::stat(parent_of(cu->home.as_string_view()))) {
                got->above_owner = i->uid;
            }
            const std::string file = std::string(cu->home.as_string_view()) + "/made";
            if (io::write_file(file, "x")) {
                if (auto i = io::stat(file)) {
                    got->file_owner = i->uid;
                    got->file_group = i->gid;
                }
            }
            const std::string dir = std::string(cu->home.as_string_view()) + "/dir";
            if (io::mkdir(dir)) {
                if (auto i = io::stat(dir)) {
                    got->dir_owner = i->uid;
                }
            }
            const std::string link = std::string(cu->home.as_string_view()) + "/link";
            if (io::symlink(file, link)) {
                if (auto i = io::lstat(link)) {
                    got->link_owner = i->uid;
                }
            }
        }
        if (auto i = io::stat("/")) {
            got->slash_owner = i->uid;
        }
        if (auto i = io::stat("/tmp")) {
            got->tmp_owner = i->uid;
        }
        if (auto i = io::stat(root_home.as_string_view()); i && i->is_directory()) {
            got->root_owner = i->uid;
            got->root_mode = static_cast<unsigned>(i->mode) & 07777u;
        }
        auto top = io::read_dir("/");
        got->listed_home = names(top, "home");
        got->listed_root = names(top, "root");
        // last: the environment's HOME gone, the account's home answers
        (void)io::unsetenv("HOME");
        auto after = io::home_dir();
        got->home_unset = after ? *after : string();
    }

    async::task<> accounts_on_a_machine(sim::world w, sim::machine_options o, string root_home, tracked_ptr<Accounts> got) {
        got->main_uid = io::uid();
        auto m = w.add_machine("m", o);
        co_await m.run(read_accounts(got, root_home));
    }

    Accounts accounts_of(uint64_t seed, sim::machine_options o, string root_home, uint64_t* trace_hash = nullptr) {
        tracked_ptr<Accounts> got = make_tracked<Accounts>();
        auto r = sim::run(seed, [o, root_home, got](sim::world w) { return accounts_on_a_machine(w, o, root_home, got); },
                          with_dir(sim::options{.faults = fault::none, .check_determinism = true}));
        EXPECT_TRUE(r) << r.error().message();
        if (r && trace_hash) {
            *trace_hash = r->trace_hash;
        }
        EXPECT_EQ(got->failure, string());
        return *got;
    }
}

// A machine given no accounts: sim, 1000:1000, /home/sim, /bin/sh, the same
// on every host whoever runs the test, root beside it, a group of each
// named after it; its home and root's on the disk (/home and /root appear
// in a listing of /), the files its tasks make its own. The values are the
// defaults of DESIGN 1585, written by hand; root's home is 0700 and an
// ordinary account's 0755, as useradd makes them on Debian
TEST(SimMachines_Tests, TheDefaultAccountIsTheSameOnEveryHost) {
    const Accounts got = accounts_of(21, sim::machine_options{}, string("/root"));
    EXPECT_EQ(got.uid, 1000u);
    EXPECT_EQ(got.euid, 1000u);
    EXPECT_EQ(got.gid, 1000u);
    EXPECT_EQ(got.egid, 1000u);
    EXPECT_EQ(got.name, string("sim"));
    EXPECT_EQ(got.home, string("/home/sim"));
    EXPECT_EQ(got.shell, string("/bin/sh"));
    EXPECT_EQ(got.current_uid, 1000u);
    EXPECT_EQ(got.current_gid, 1000u);
    EXPECT_EQ(got.root_home, string("/root"));
    EXPECT_EQ(got.by_zero, string("root"));
    EXPECT_TRUE(got.no_name);
    EXPECT_TRUE(got.no_id);
    EXPECT_TRUE(got.nul_name);
    EXPECT_EQ(got.own_group, 1000u);
    EXPECT_EQ(got.group_zero, string("root"));
    EXPECT_TRUE(got.no_group);
    EXPECT_EQ(got.ids, vector<uint32_t>{1000u});
    EXPECT_EQ(got.root_ids, vector<uint32_t>{0u});
    EXPECT_EQ(got.home_dir, string("/home/sim"));
    EXPECT_EQ(got.user, string("sim"));
    EXPECT_EQ(got.logname, string("sim"));
    EXPECT_EQ(got.home_env, string("/home/sim"));
    EXPECT_EQ(got.home_owner, 1000u);
    EXPECT_EQ(got.home_group, 1000u);
    EXPECT_EQ(got.home_mode, 0755u);
    EXPECT_EQ(got.above_owner, 0u);
    EXPECT_EQ(got.root_owner, 0u);
    EXPECT_EQ(got.root_mode, 0700u);
    EXPECT_TRUE(got.listed_home);
    EXPECT_TRUE(got.listed_root);
    EXPECT_EQ(got.file_owner, 1000u);
    EXPECT_EQ(got.file_group, 1000u);
    EXPECT_EQ(got.dir_owner, 1000u);
    EXPECT_EQ(got.link_owner, 1000u);
    EXPECT_EQ(got.slash_owner, 0u);
    EXPECT_EQ(got.tmp_owner, 0u);
    EXPECT_EQ(got.main_uid, 1000u);   // the run's main machine has the default account too
    EXPECT_EQ(got.home_unset, string("/home/sim"));
}

// Accounts and groups given: the first is the one the tasks run as; root
// given with a home of its own is not added again; the groups are the ones
// given, root's added (none per account then: "ann" names no group); the
// environment given wins over the account's variables, the others are the
// account's
TEST(SimMachines_Tests, TheGivenAccountsAndGroups) {
    sim::machine_options o{
        .environment = {{string("USER"), string("given")}},
        .users = {io::user{.uid = 501, .gid = 20, .name = string("ann"), .full_name = string("Ann"), .home = string("/Users/ann"), .shell = string("/bin/zsh")},
                  io::user{.uid = 0, .gid = 0, .name = string("root"), .home = string("/var/root"), .shell = string("/bin/sh")}},
        .groups = {io::group{.gid = 20, .name = string("staff")}, io::group{.gid = 80, .name = string("admin")}},
    };
    const Accounts got = accounts_of(22, o, string("/var/root"));
    EXPECT_EQ(got.uid, 501u);
    EXPECT_EQ(got.gid, 20u);
    EXPECT_EQ(got.name, string("ann"));
    EXPECT_EQ(got.home, string("/Users/ann"));
    EXPECT_EQ(got.shell, string("/bin/zsh"));
    EXPECT_EQ(got.root_home, string("/var/root"));
    EXPECT_EQ(got.by_zero, string("root"));
    EXPECT_EQ(got.own_group, 99u);   // groups given: none named after an account
    EXPECT_EQ(got.group_zero, string("root"));
    EXPECT_EQ(got.ids, vector<uint32_t>{20u});
    EXPECT_EQ(got.home_dir, string("/Users/ann"));
    EXPECT_EQ(got.user, string("given"));
    EXPECT_EQ(got.logname, string("ann"));
    EXPECT_EQ(got.home_env, string("/Users/ann"));
    EXPECT_EQ(got.home_owner, 501u);
    EXPECT_EQ(got.home_group, 20u);
    EXPECT_EQ(got.root_owner, 0u);
    EXPECT_EQ(got.root_mode, 0700u);
    EXPECT_FALSE(got.listed_home);   // no account's home under /home
    EXPECT_FALSE(got.listed_root);
    EXPECT_EQ(got.file_owner, 501u);
    EXPECT_EQ(got.file_group, 20u);
    EXPECT_EQ(got.home_unset, string("/Users/ann"));
}

// The boundaries of an account: the largest id that names one (2^32 - 2;
// uint32_t(-1) names none) and an account of id 0 under another name, which
// stands for root (no "root" is added); an account with no home has none
// (home_dir: no_such_file_or_directory, no HOME) and its files are its own
TEST(SimMachines_Tests, TheBoundariesOfAnAccount) {
    sim::machine_options o{
        .users = {io::user{.uid = 4294967294u, .gid = 4294967294u, .name = string("last")},
                  io::user{.uid = 0, .gid = 0, .name = string("admin"), .home = string("/root")}},
    };
    const Accounts got = accounts_of(23, o, string("/root"));
    EXPECT_EQ(got.uid, 4294967294u);
    EXPECT_EQ(got.gid, 4294967294u);
    EXPECT_EQ(got.name, string("last"));
    EXPECT_EQ(got.home, string());
    EXPECT_EQ(got.home_dir, string());   // none
    EXPECT_EQ(got.home_env, string());
    EXPECT_EQ(got.root_home, string());  // no account is named root
    EXPECT_EQ(got.by_zero, string("admin"));
    EXPECT_EQ(got.own_group, 4294967294u);
    EXPECT_EQ(got.group_zero, string("admin"));   // root's group is admin's, named after it
    EXPECT_EQ(got.root_owner, 0u);
    EXPECT_EQ(got.root_mode, 0700u);
    EXPECT_EQ(got.home_unset, string());
}

namespace {
    // An option refused by add_machine with std::invalid_argument
    bool refused(sim::world w, const char* name, sim::machine_options o) {
        try {
            (void)w.add_machine(name, o);
        } catch (const std::invalid_argument&) {
            return true;
        }
        return false;
    }

    async::task<> refusals(sim::world w, tracked_ptr<int> count) {
        using U = io::user;
        using G = io::group;
        const string nul(std::string_view("a\0b", 3));
        *count += refused(w, "r1", sim::machine_options{.users = {U{.uid = 1, .name = string()}}});
        *count += refused(w, "r2", sim::machine_options{.users = {U{.uid = 1, .name = nul}}});
        *count += refused(w, "r3", sim::machine_options{.users = {U{.uid = 1, .name = string("a"), .home = nul}}});
        *count += refused(w, "r4", sim::machine_options{.users = {U{.uid = 1, .name = string("a"), .shell = nul}}});
        *count += refused(w, "r5", sim::machine_options{.users = {U{.uid = uint32_t(-1), .name = string("a")}}});
        *count += refused(w, "r6", sim::machine_options{.users = {U{.uid = 1, .gid = uint32_t(-1), .name = string("a")}}});
        *count += refused(w, "r7", sim::machine_options{.users = {U{.uid = 1, .name = string("a")}, U{.uid = 2, .name = string("a")}}});
        *count += refused(w, "r8", sim::machine_options{.users = {U{.uid = 1, .name = string("a")}, U{.uid = 1, .name = string("b")}}});
        *count += refused(w, "r9", sim::machine_options{.groups = {G{.gid = 1, .name = string()}}});
        *count += refused(w, "r10", sim::machine_options{.groups = {G{.gid = uint32_t(-1), .name = string("g")}}});
        *count += refused(w, "r11", sim::machine_options{.groups = {G{.gid = 1, .name = string("g")}, G{.gid = 2, .name = string("g")}}});
        *count += refused(w, "r12", sim::machine_options{.groups = {G{.gid = 1, .name = string("g")}, G{.gid = 1, .name = string("h")}}});
        // and taken: the same name for an account and a group, a home
        // that is no absolute path (made nowhere)
        *count += 100 * refused(w, "ok", sim::machine_options{.users = {U{.uid = 1, .gid = 1, .name = string("a"), .home = string("rel")}},
                                                            .groups = {G{.gid = 1, .name = string("a")}}});
        co_return;
    }
}

// What no lookup could find, or two accounts answering one name or id, is
// refused at add_machine (std::invalid_argument), before the machine is made
TEST(SimMachines_Tests, AnAccountNoLookupCouldFindIsRefused) {
    tracked_ptr<int> count = make_tracked<int>(0);
    auto r = sim::run(24, [count](sim::world w) { return refusals(w, count); }, with_dir(sim::options{.faults = fault::none}));
    ASSERT_TRUE(r) << r.error().message();
    EXPECT_EQ(*count, 12);
}

namespace {
    struct HomeRefusals {
        bool dot_dot = false, trailing = false, too_long = false;
    };

    async::task<> home_refusals(sim::world w, tracked_ptr<HomeRefusals> got) {
        using U = io::user;
        got->dot_dot = refused(w, "h1", sim::machine_options{.users = {U{.uid = 5, .name = string("app"), .home = string("/home/../srv/app")}}});
        got->trailing = refused(w, "h2", sim::machine_options{.users = {U{.uid = 5, .name = string("app"), .home = string("/srv/app/")}}});
        got->too_long = refused(w, "h3", sim::machine_options{.users = {U{.uid = 5, .name = string("app"), .home = string("/home/" + std::string(256, 'x'))}}});
        co_return;
    }
}

// A home the disk would not hold as given is refused at add_machine
// (std::invalid_argument, DESIGN 1585). One that is no clean path was made
// as it stood: "/home/../srv/app" left /home an entry ".." no path reaches,
// and /srv/app was never made. One the disk cannot make, a name of 256
// bytes that io's resolve refuses (ENAMETOOLONG), was taken without a
// word: home_dir answered a directory no call could reach
TEST(SimMachines_Tests, AHomeTheDiskWouldNotHoldIsRefused) {
    tracked_ptr<HomeRefusals> got = make_tracked<HomeRefusals>();
    auto r = sim::run(25, [got](sim::world w) { return home_refusals(w, got); }, with_dir(sim::options{.faults = fault::none}));
    ASSERT_TRUE(r) << r.error().message();
    EXPECT_TRUE(got->dot_dot);
    EXPECT_TRUE(got->trailing);
    EXPECT_TRUE(got->too_long);
}

namespace {
    struct Owners {
        uint32_t process = 99, power = 99, home_after = 99;   // the files' owners after each crash, the home's after the power loss
        bool process_there = false, power_there = false;
    };

    async::task<> make_files() {
        (void)co_await io::async_write_file("/home/sim/kept", string("x"));
        (void)io::write_file("/home/sim/synced", "y");
        for (const char* path : {"/home/sim/synced", "/home/sim"}) {
            if (auto f = io::open(path)) {
                (void)f->sync();
                (void)f->close();
            }
        }
    }

    async::task<> read_owner(std::string path, uint32_t* owner, bool* there) {
        auto i = io::stat(path);
        *there = bool(i);
        *owner = i ? i->uid : 99;
        co_return;
    }

    async::task<> owners_after_crashes(sim::world w, tracked_ptr<Owners> got) {
        auto m = w.add_machine("m");
        co_await m.run(make_files());
        m.crash(io::crash_kind::process);
        m.restart();
        co_await m.run(read_owner("/home/sim/kept", &got->process, &got->process_there));
        m.crash(io::crash_kind::power);
        m.restart();
        co_await m.run(read_owner("/home/sim/synced", &got->power, &got->power_there));
        bool home = false;
        co_await m.run(read_owner("/home/sim", &got->home_after, &home));
    }
}

// The owner of a file is kept by the disk as its data is: after a process's
// crash the file and its owner are there; after a power loss a synced file
// is, with its owner, and the account's home, made with the machine, too
TEST(SimMachines_Tests, AFilesOwnerOutlivesACrash) {
    tracked_ptr<Owners> got = make_tracked<Owners>();
    auto r = sim::run(25, [got](sim::world w) { return owners_after_crashes(w, got); }, with_dir(sim::options{.faults = fault::none}));
    ASSERT_TRUE(r) << r.error().message();
    EXPECT_TRUE(got->process_there);
    EXPECT_EQ(got->process, 1000u);
    EXPECT_TRUE(got->power_there);
    EXPECT_EQ(got->power, 1000u);
    EXPECT_EQ(got->home_after, 1000u);
}

namespace {
    async::task<> uid_in_a_job(tracked_ptr<uint32_t> got) {
        *got = co_await async::spawn_blocking([] { return io::uid(); });
    }

    async::task<> job_on_a_machine(sim::world w, tracked_ptr<uint32_t> got) {
        auto m = w.add_machine("m", sim::machine_options{.users = {io::user{.uid = 77, .gid = 78, .name = string("job")}}});
        co_await m.run(uid_in_a_job(got));
    }
}

// A blocking job a machine's task starts runs as the machine's account: it
// runs in no frame of the machine, and the step's machine answers
TEST(SimMachines_Tests, ABlockingJobRunsAsTheMachinesAccount) {
    tracked_ptr<uint32_t> got = make_tracked<uint32_t>(0u);
    auto r = sim::run(26, [got](sim::world w) { return job_on_a_machine(w, got); }, with_dir(sim::options{.faults = fault::none}));
    ASSERT_TRUE(r) << r.error().message();
    EXPECT_EQ(*got, 77u);
}

namespace {
    // The process made another account (the hook of src/io/user_test.h) with
    // another HOME, USER and LOGNAME, put back at the end
    struct OtherProcessAccount {
        std::string home, user, logname;
        bool had_home, had_user, had_logname;

        static bool elsewhere(io::user& u) {
            u = io::user{.uid = 4242, .gid = 4243, .name = string("elsewhere"), .home = string("/elsewhere"), .shell = string("/bin/false")};
            return true;
        }

        static void keep(const char* name, std::string& value, bool& had) {
            const char* v = ::getenv(name);
            had = v != nullptr;
            value = v ? v : "";
        }

        static void put_back(const char* name, const std::string& value, bool had) {
            if (had) {
                ::setenv(name, value.c_str(), 1);
            } else {
                ::unsetenv(name);
            }
        }

        OtherProcessAccount() {
            keep("HOME", home, had_home);
            keep("USER", user, had_user);
            keep("LOGNAME", logname, had_logname);
            ::setenv("HOME", "/elsewhere", 1);
            ::setenv("USER", "elsewhere", 1);
            ::setenv("LOGNAME", "elsewhere", 1);
            io::detail::process_account_test_hook.store(&elsewhere, std::memory_order_release);
        }

        ~OtherProcessAccount() {
            io::detail::process_account_test_hook.store(nullptr, std::memory_order_release);
            put_back("HOME", home, had_home);
            put_back("USER", user, had_user);
            put_back("LOGNAME", logname, had_logname);
        }
    };
}

// The same seed answers alike whatever account runs it: the answers and the
// trace of a run under the test's process account, and of the same run with
// the process made another account with another HOME, USER and LOGNAME, are
// equal; outside the run the other account is what io reads (the hook is
// live, the comparison is no vacuous one)
TEST(SimMachines_Tests, TheSameSeedAnswersAlikeWhateverAccountRunsIt) {
    uint64_t hash_here = 0, hash_elsewhere = 0;
    const Accounts here = accounts_of(27, sim::machine_options{}, string("/root"), &hash_here);
    Accounts elsewhere;
    {
        OtherProcessAccount other;
        EXPECT_EQ(io::uid(), 4242u);
        EXPECT_EQ(io::gid(), 4243u);
        auto cu = io::current_user();
        ASSERT_TRUE(cu);
        EXPECT_EQ(cu->name, string("elsewhere"));
        auto h = io::home_dir();
        ASSERT_TRUE(h);
        EXPECT_EQ(*h, string("/elsewhere"));
        elsewhere = accounts_of(27, sim::machine_options{}, string("/root"), &hash_elsewhere);
    }
    EXPECT_NE(hash_here, 0u);
    EXPECT_EQ(hash_here, hash_elsewhere);
    EXPECT_EQ(here.uid, elsewhere.uid);
    EXPECT_EQ(here.name, elsewhere.name);
    EXPECT_EQ(here.home_dir, elsewhere.home_dir);
    EXPECT_EQ(here.user, elsewhere.user);
    EXPECT_EQ(here.logname, elsewhere.logname);
    EXPECT_EQ(here.ids, elsewhere.ids);
    EXPECT_EQ(here.file_owner, elsewhere.file_owner);
    EXPECT_EQ(io::uid(), uint32_t(::getuid()));   // the hook gone
}

namespace {
    // What every function the package routes answers, as plain text: read on
    // the test's thread before the run, and on a thread outside the run while
    // it goes on (plain data only, pitfall 11)
    struct ProcessReads {
        uint32_t uid = 0;
        std::string current;        // current_user()
        std::string by_name;        // lookup_user(its name)
        std::string by_uid;         // lookup_user(its uid)
        std::string group_by_gid;   // lookup_group(its gid)
        std::string group_by_name;  // lookup_group(that group's name)
        std::string ids;            // group_ids()
        std::string ids_of;         // group_ids(current_user())
        std::string home, data, config, cache, state, runtime;
        uint32_t scope = 0;         // scope_of(fe80::1%lo0)
        bool operator==(const ProcessReads&) const = default;
    };

    std::string text_of(const expected<io::user, io::error>& u) {
        if (!u) {
            return "error: " + std::string(u.error().message().as_string_view());
        }
        return std::to_string(u->uid) + ":" + std::to_string(u->gid) + ":" + std::string(u->name.as_string_view()) + ":" +
               std::string(u->home.as_string_view()) + ":" + std::string(u->shell.as_string_view());
    }

    std::string text_of(const expected<io::group, io::error>& g) {
        if (!g) {
            return "error: " + std::string(g.error().message().as_string_view());
        }
        return std::to_string(g->gid) + ":" + std::string(g->name.as_string_view());
    }

    std::string text_of(const expected<vector<uint32_t>, io::error>& ids) {
        if (!ids) {
            return "error: " + std::string(ids.error().message().as_string_view());
        }
        std::string t;
        for (uint32_t id : *ids) {
            t += std::to_string(id) + ",";
        }
        return t;
    }

    std::string text_of(const expected<string, io::error>& d) {
        return d ? std::string(d->as_string_view()) : "error: " + std::string(d.error().message().as_string_view());
    }

    ProcessReads read_the_process() {
        ProcessReads p;
        p.uid = io::uid();
        auto me = io::current_user();
        p.current = text_of(me);
        if (me) {
            p.by_name = text_of(io::lookup_user(me->name.as_string_view()));
            p.by_uid = text_of(io::lookup_user(me->uid));
            auto g = io::lookup_group(me->gid);
            p.group_by_gid = text_of(g);
            if (g) {
                p.group_by_name = text_of(io::lookup_group(g->name.as_string_view()));
            }
            p.ids_of = text_of(io::group_ids(*me));
        }
        p.ids = text_of(io::group_ids());
        p.home = text_of(io::home_dir());
        p.data = text_of(io::data_dir());
        p.config = text_of(io::config_dir());
        p.cache = text_of(io::cache_dir());
        p.state = text_of(io::state_dir());
        p.runtime = text_of(io::runtime_dir());
        p.scope = net::detail::scope_of(net::ip_address("fe80::1%lo0"));
        return p;
    }

    async::task<> reads_from_a_thread(sim::world w, ProcessReads* outside) {
        (void)w.add_machine("m", sim::machine_options{.users = {io::user{.uid = 31, .gid = 31, .name = string("m")}}});
        std::thread t([outside] { *outside = read_the_process(); });
        t.join();
        co_return;
    }
}

// Outside a run, and on a thread outside the run while it goes on, every
// function the package routes answers the process's as before: each has a
// test of its own of the run's thread (running() and on_world_thread()),
// and one that took running() alone would answer the run's machine here
TEST(SimMachines_Tests, OutsideTheRunTheAccountIsTheProcesss) {
    const ProcessReads before = read_the_process();
    EXPECT_EQ(before.uid, uint32_t(::getuid()));
    ProcessReads outside;
    auto r = sim::run(28, [&outside](sim::world w) { return reads_from_a_thread(w, &outside); }, with_dir(sim::options{.faults = fault::none}));
    ASSERT_TRUE(r) << r.error().message();
    EXPECT_EQ(outside.uid, before.uid);
    EXPECT_EQ(outside.current, before.current);
    EXPECT_EQ(outside.by_name, before.by_name);
    EXPECT_EQ(outside.by_uid, before.by_uid);
    EXPECT_EQ(outside.group_by_gid, before.group_by_gid);
    EXPECT_EQ(outside.group_by_name, before.group_by_name);
    EXPECT_EQ(outside.ids, before.ids);
    EXPECT_EQ(outside.ids_of, before.ids_of);
    EXPECT_EQ(outside.home, before.home);
    EXPECT_EQ(outside.data, before.data);
    EXPECT_EQ(outside.config, before.config);
    EXPECT_EQ(outside.cache, before.cache);
    EXPECT_EQ(outside.state, before.state);
    EXPECT_EQ(outside.runtime, before.runtime);
    EXPECT_EQ(outside.scope, before.scope);
    EXPECT_TRUE(read_the_process() == before);
}
