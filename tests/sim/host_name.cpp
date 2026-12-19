//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The host name net reads, inside a run of sgcl::sim (DESIGN 1461): the name
// of the run's machine the reading task runs on (machine_options::hostname),
// never the real machine's, so a run replayed on another machine sends the
// same bytes. Two machines, mx.sim.test and client.sim.test: over the
// simulated network the EHLO the client sends and the greeting of the SMTP
// server, the APOP banner of the POP3 server and the sysName an SNMP agent
// answers; by a direct call on the machine the mDNS responder's label, %l
// and %L of an ssh configuration and the resolver's host name with the
// search list it gives. Before, each was the real machine's
// (::gethostname with no branch on the run). What the same reads give
// outside a run: tests/net/host_name_reads.cpp. The search list a lookup
// takes, through the process-wide cache of resolv.conf: in each run the
// run's machine's domain, outside a run the real host's, whichever thread
// read the file first (the cache had kept the host of the thread that read
// the file first, for every lookup after it).
#include <tests/types.h>
#include <sgcl/async.h>
#include <sgcl/encoding.h>
#include <sgcl/io/os.h>
#include <sgcl/net.h>
#include <sgcl/net/imap.h>
#include <sgcl/net/pop3.h>
#include <sgcl/net/smtp.h>
#include <sgcl/net/snmp.h>
#include <sgcl/net/ssh.h>
#include <sgcl/sim.h>
#include <src/net/detail/resolv_conf.h>
#include <src/net/mdns_state.h>
#include <tests/common/temp_dir.h>
#include <tests/sim/sim_test.h>

#include <csignal>
#include <cstdint>
#include <fstream>
#include <string>
#include <thread>
#include <unistd.h>
#include <vector>

namespace {
    using namespace std::chrono_literals;
    using sim_test::with_dir;
    namespace smtp = sgcl::net::smtp;
    namespace pop3 = sgcl::net::pop3;
    namespace snmp = sgcl::net::snmp;

    // What the run read (its one thread alone), compared after it
    struct Read {
        string smtp_greeting;
        string ehlo;
        string pop3_greeting;
        string sys_name;
        string mdns_label;
        string ssh_tokens;
        string resolver_name;
        string search;
        string failure;   // the first step that did not come to its read
    };

    async::task<> serve_smtp(smtp::server s, net::listener l) {
        (void)co_await s.async_serve(l);
    }

    async::task<> serve_pop3(pop3::server s, net::listener l) {
        (void)co_await s.async_serve(l);
    }

    async::task<> serve_snmp(snmp::agent a) {
        (void)co_await a.async_serve(string(":161"));
    }

    // An SMTP session from the client's machine: the greeting, one message
    async::task<> send_one(tracked_ptr<Read> got) {
        auto c = co_await smtp::client::async_connect(string("smtp://mx:25"));
        if (!c) {
            got->failure = string::concat("smtp connect: ", c.error().message());
            co_return;
        }
        got->smtp_greeting = c->greeting();
        encoding::email m("a@example.com", {"b@example.com"}, "ehlo", "x\n");
        if (auto s = co_await c->async_send(m); !s) {
            got->failure = string::concat("smtp send: ", s.error().message());
        }
        (void)c->close();
    }

    async::task<> pop3_banner(tracked_ptr<Read> got) {
        pop3::client::options o;
        o.security = pop3::security::none;
        auto c = co_await pop3::client::async_connect(string("mx:110"), o);
        if (!c) {
            got->failure = string::concat("pop3 connect: ", c.error().message());
            co_return;
        }
        got->pop3_greeting = c->greeting();
        (void)c->close();
    }

    async::task<> sys_name(tracked_ptr<Read> got) {
        snmp::options o;
        o.user = snmp::user{.name = "noauth"};
        auto c = co_await snmp::client::async_connect(string("mx:161"), o);
        if (!c) {
            got->failure = string::concat("snmp connect: ", c.error().message());
            co_return;
        }
        auto v = co_await c->async_get(snmp::oid("1.3.6.1.2.1.1.5.0"));
        if (!v || !v->as_text()) {
            got->failure = string::concat("snmp get: ", v ? string("not a text") : v.error().message());
            co_return;
        }
        got->sys_name = *v->as_text();
        (void)c->close();
    }

    // The agent made on the machine: its constructor reads the name for sysName
    async::task<snmp::agent> make_agent() {
        snmp::agent a;
        a.users = {snmp::user{.name = "noauth"}};
        co_return a;
    }

    // The reads no network carries, by a direct call on the machine
    async::task<> direct_reads(tracked_ptr<Read> got) {
        got->mdns_label = string(net::detail::mdns_machine_label());
        auto cfg = net::ssh::config::parse("Host h\n  IdentityFile /keys/%l/%L\n");
        if (cfg) {
            auto h = cfg->resolve("h");
            if (h && h->identity_files.size() == 1) {
                got->ssh_tokens = h->identity_files[0];
            }
        }
        const std::string name = net::detail::host_name();
        got->resolver_name = string(name);
        const auto conf = net::detail::parse_resolv_conf("nameserver 10.0.0.9\n", name);
        if (conf.search.size() == 1) {
            got->search = string(conf.search[0]);
        }
        co_return;
    }

    // The resolver's read made by a thread of the program while the run goes on
    async::task<> read_from_a_thread(sim::world w, std::string* outside) {
        (void)w.add_machine("mx", sim::machine_options{.hostname = string("mx.sim.test")});
        std::thread t([outside] { *outside = net::detail::host_name(); });   // plain data only (pitfall 11)
        t.join();
        co_return;
    }

    // The search list of the cached configuration, as a lookup takes it
    struct Searched {
        string first;
        size_t count = 0;
    };

    async::task<> search_of_the_cache(tracked_ptr<Searched> got) {
        auto conf = net::detail::resolv_conf_cache().get();
        got->count = conf->search.size();
        if (!conf->search.empty()) {
            got->first = string(conf->search[0]);
        }
        co_return;
    }

    async::task<> search_on_a_machine(sim::world w, string host, tracked_ptr<Searched> got) {
        auto m = w.add_machine("m", sim::machine_options{.hostname = host});
        co_await m.run(search_of_the_cache(got));
    }

    // What the blocking jobs of a machine read: a job a task of the machine
    // submitted, and a job that job submitted (go_blocking from the job)
    struct JobReads {
        string role;          // io::getenv("ROLE"); "(none)" when the machine has none
        string host;          // io::hostname()
        string nested_role;   // the same in the job the job submitted
        string nested_host;
        string file;          // /tmp/role of the machine's disk, which the task wrote; "(none)" when not there
        string nested_file;
        bool nested_ran = false;
    };

    string role_here() {
        auto v = io::getenv("ROLE");
        return v ? *v : string("(none)");
    }

    string file_here() {
        auto f = io::read_file("/tmp/role");
        return f ? string(std::string_view(reinterpret_cast<const char*>(f->data()), f->size())) : string("(none)");
    }

    string host_here() {
        auto h = io::hostname();
        return h ? *h : string("(error)");
    }

    async::task<> jobs_of_the_machine(tracked_ptr<JobReads> got) {
        (void)io::write_file("/tmp/role", "b-file");
        co_await async::spawn_blocking([got] {
            got->role = role_here();
            got->host = host_here();
            got->file = file_here();
            async::go_blocking([got] {
                got->nested_role = role_here();
                got->nested_host = host_here();
                got->nested_file = file_here();
                got->nested_ran = true;
            });
        });
        for (int i = 0; i < 100 && !got->nested_ran; ++i) {
            co_await async::sleep(1ms);
        }
    }

    async::task<> jobs_on_b(sim::world w, tracked_ptr<JobReads> got) {
        auto b = w.add_machine("b", sim::machine_options{.environment = {{string("ROLE"), string("b-role")}}, .hostname = string("b.sim.test")});
        co_await b.run(jobs_of_the_machine(got));
    }

    // A timer a blocking job of machine b armed (a stop_source's deadline),
    // then b crashed before it was due
    struct Armed {
        async::stop_source source;
        bool stopped = false;
    };

    async::task<> arm_in_a_job(tracked_ptr<Armed> a) {
        co_await async::spawn_blocking([a] { a->source.stop_after(10ms); });
    }

    // Signals a blocking job of machine b registered: what reached them
    // after a signal to main and after one to b
    struct Registered {
        int after_main = -1;   // 0: nothing
        int after_b = -1;
    };

    async::task<> register_in_a_job(tracked_ptr<Registered> got, sim::world w, sim::machine b) {
        async::channel<int> ch = co_await async::spawn_blocking([] { return async::signals({SIGUSR1}); });
        w.main_machine().signal(SIGUSR1);
        co_await async::sleep(1ms);
        auto first = ch.try_receive();
        got->after_main = first ? *first : 0;
        b.signal(SIGUSR1);
        co_await async::sleep(1ms);
        auto second = ch.try_receive();
        got->after_b = second ? *second : 0;
    }

    async::task<> signals_of_b(sim::world w, tracked_ptr<Registered> got) {
        auto b = w.add_machine("b");
        co_await b.run(register_in_a_job(got, w, b));
    }

    async::task<> timer_of_a_crashed_machine(sim::world w, tracked_ptr<Armed> a) {
        auto b = w.add_machine("b");
        co_await b.run(arm_in_a_job(a));
        b.crash();
        co_await async::sleep(50ms);
        a->stopped = a->source.stop_requested();
    }

    async::task<> reads_of_the_run(sim::world w, tracked_ptr<Read> got) {
        auto mx = w.add_machine("mx", sim::machine_options{.hostname = string("mx.sim.test")});
        auto client = w.add_machine("client", sim::machine_options{.hostname = string("client.sim.test")});

        smtp::server s;
        tracked_ptr<Read> to = got;
        s.handle([to](smtp::message m) {
            to->ehlo = m.envelope().helo;
        });
        auto sl = co_await mx.run(net::tcp::async_listen(":25"));
        w.check(bool(sl), "smtp listening");
        async::go(mx.run(serve_smtp(s, *sl)));

        net::imap::memory_backend mail;
        mail.add_user("alice", "secret");
        pop3::server p;
        p.backend = mail;
        p.apop_secret = [](const string&) -> optional<string> {
            return string("secret");
        };
        auto pl = co_await mx.run(net::tcp::async_listen(":110"));
        w.check(bool(pl), "pop3 listening");
        async::go(mx.run(serve_pop3(p, *pl)));

        snmp::agent a = co_await mx.run(make_agent());
        async::go(mx.run(serve_snmp(a)));

        co_await client.run(send_one(got));
        co_await client.run(pop3_banner(got));
        co_await client.run(sys_name(got));
        co_await mx.run(direct_reads(got));
        s.close();
        p.close();
        a.close();
    }
}

TEST(SimHostName_Tests, NetReadsTheRunsMachineNameNotTheRealOne) {
    tracked_ptr<Read> got = make_tracked<Read>();
    auto r = sim::run(1, [got](sim::world w) { return reads_of_the_run(w, got); },
                      with_dir(sim::options{.faults = fault::none, .check_determinism = true}));
    ASSERT_TRUE(r) << r.error().message();
    EXPECT_EQ(got->failure, string()) << got->failure;
    EXPECT_EQ(got->ehlo, string("client.sim.test"));                         // smtp/client.cpp
    EXPECT_EQ(got->smtp_greeting, string("mx.sim.test ESMTP ready"));        // smtp/server.cpp
    EXPECT_TRUE(got->pop3_greeting.as_string_view().ends_with("@mx.sim.test>")) << got->pop3_greeting;   // pop3/server.cpp
    EXPECT_EQ(got->sys_name, string("mx.sim.test"));                         // snmp/agent.cpp
    EXPECT_EQ(got->mdns_label, string("mx"));                                // mdns.cpp
    EXPECT_EQ(got->ssh_tokens, string("/keys/mx.sim.test/mx"));              // ssh/config.cpp
    EXPECT_EQ(got->resolver_name, string("mx.sim.test"));                    // detail/resolv_conf.h
    EXPECT_EQ(got->search, string("sim.test."));
}

// On a thread outside the run, while the run goes on, the reads are the
// process's own (the system's name), as io::hostname's are (sim README,
// "Machines")
TEST(SimHostName_Tests, AThreadOutsideTheRunReadsTheSystemsName) {
    char name[256] = {};
    ASSERT_EQ(::gethostname(name, sizeof name), 0);
    std::string outside;
    auto r = sim::run(2, [&outside](sim::world w) { return read_from_a_thread(w, &outside); },
                      with_dir(sim::options{.faults = fault::none}));
    ASSERT_TRUE(r) << r.error().message();
    EXPECT_EQ(outside, std::string(name));
}

// A blocking job runs in no frame of its own: it reads the environment, the
// host name and the disk of the machine whose task submitted it, and so does
// a job that job submitted (sim README, "Machines"). Before, the first read
// the main machine's (no frame, no machine: main's), and so did the second
// after the frame's fallback of package 1585's first round, which reached
// the job's step but not a submit from it; both read main's disk, which has
// no /tmp/role. Machine b's are set by the test; main has no ROLE and is
// named "main"
TEST(SimHostName_Tests, ABlockingJobReadsItsMachinesEnvironmentAndName) {
    tracked_ptr<JobReads> got = make_tracked<JobReads>();
    auto r = sim::run(5, [got](sim::world w) { return jobs_on_b(w, got); }, with_dir(sim::options{.faults = fault::none}));
    ASSERT_TRUE(r) << r.error().message();
    EXPECT_EQ(got->role, string("b-role"));
    EXPECT_EQ(got->host, string("b.sim.test"));
    ASSERT_TRUE(got->nested_ran);
    EXPECT_EQ(got->nested_role, string("b-role"));
    EXPECT_EQ(got->nested_host, string("b.sim.test"));
    EXPECT_EQ(got->file, string("b-file"));
    EXPECT_EQ(got->nested_file, string("b-file"));
}

// A timer a blocking job armed belongs to the job's machine: the machine's
// crash stops it, as it stops the timers its tasks armed. Before, the
// timer carried no machine and fired after the crash
TEST(SimHostName_Tests, ATimerAJobArmedStopsWithItsMachine) {
    tracked_ptr<Armed> a = make_tracked<Armed>();
    auto r = sim::run(6, [a](sim::world w) { return timer_of_a_crashed_machine(w, a); }, with_dir(sim::options{.faults = fault::none}));
    ASSERT_TRUE(r) << r.error().message();
    EXPECT_FALSE(a->stopped);
}

// Signals a blocking job registered are its machine's: a signal to main
// reaches nothing of them, one to the job's machine reaches them. Before,
// the job's registration went to main (no frame, no machine: main's)
TEST(SimHostName_Tests, SignalsAJobRegisteredAreItsMachines) {
    tracked_ptr<Registered> got = make_tracked<Registered>();
    auto r = sim::run(7, [got](sim::world w) { return signals_of_b(w, got); }, with_dir(sim::options{.faults = fault::none}));
    ASSERT_TRUE(r) << r.error().message();
    EXPECT_EQ(got->after_main, 0);
    EXPECT_EQ(got->after_b, SIGUSR1);
}

// The road of a lookup (net::detail::resolv_conf_cache) over a file without
// a search line: two runs, two seeds, two machine names, then the main
// thread outside a run. The file is read once (within five seconds of the
// first get, its stamp unchanged); the host's domain is applied at each get
// on the caller's thread. Expected values by hand: the domain is what
// follows the first dot of the name, rooted (resolv.conf(5), "domain")
TEST(SimHostName_Tests, TheCachedSearchListIsTheCallersMachines) {
    auto& cache = net::detail::resolv_conf_cache();
    const std::string previous = cache.path();
    sgcl_test::TempDir dir("sgcl-sim-resolv");
    const std::string path = (dir / "resolv.conf").string();
    std::ofstream(path, std::ios::trunc) << "nameserver 10.0.0.9\n";
    cache.set_path(path);

    auto in_a_run = [](uint64_t seed, const char* host) {
        tracked_ptr<Searched> got = make_tracked<Searched>();
        string name(host);
        auto r = sim::run(seed, [got, name](sim::world w) { return search_on_a_machine(w, name, got); },
                          with_dir(sim::options{.faults = fault::none}));
        EXPECT_TRUE(r) << r.error().message();
        return got;
    };
    auto one = in_a_run(3, "x.one.test");
    EXPECT_EQ(one->count, 1u);
    EXPECT_EQ(one->first, string("one.test."));
    auto two = in_a_run(4, "y.two.test");
    EXPECT_EQ(two->count, 1u);
    EXPECT_EQ(two->first, string("two.test."));

    char name[256] = {};
    ASSERT_EQ(::gethostname(name, sizeof name), 0);
    std::string real(name);
    std::vector<std::string> expected;
    if (size_t dot = real.find('.'); dot != std::string::npos && dot + 1 < real.size() && real.substr(dot + 1) != ".") {
        std::string domain = real.substr(dot + 1);
        expected.push_back(domain.back() == '.' ? domain : domain + ".");
    }
    EXPECT_EQ(cache.get()->search, expected) << "outside a run, the host " << real;
    cache.set_path(previous);
}
