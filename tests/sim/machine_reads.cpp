//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// Three reads of the machine inside a run of sgcl::sim (DESIGN 1579; package
// 1461's report, "ITEM 2 POINT 4", points 1, 2 and 5): each answered the real
// machine's in a run, so a run replayed on another machine went another way.
//   - net::interfaces (getifaddrs), which the mDNS responder chooses its
//     interfaces and decides who is on its link by: in a run, on its thread,
//     the machine's simulated address, one interface;
//   - io::home_dir, which ssh's configuration expands `~` and %d through:
//     the machine's HOME, else its account's home (DESIGN 1585), or its
//     error, never the process's account; %i and %u are the machine's
//     account's too (tests/sim/machines.cpp holds the accounts' own tests);
//   - resolv.conf, which the typed lookups, dnssec, dns_update and the DNS
//     server's resolver take their servers and search list from: the file
//     of the machine's disk or none, kept per machine and run.
// Then, DESIGN 1585: the directories under the home (macOS's data_dir),
// runtime_dir and a zone's interface (scope_of), the machine's in a run.
// Outside a run, and on a thread outside the run while it goes on, each is
// the process's as before. tests/sim/host_name.cpp holds the host name's.
#include <tests/expected_access.h>
#include <tests/types.h>
#include <sgcl/async.h>
#include <sgcl/crypto.h>
#include <sgcl/encoding.h>
#include <sgcl/io.h>
#include <sgcl/net.h>
#include <sgcl/net/ssh.h>
#include <sgcl/sim.h>
#include <src/net/detail/mdns_engine.h>
#include <src/net/detail/resolv_conf.h>
#include <src/net/detail/sockaddr.h>
#include <src/crypto/x509_test.h>
#include <tests/common/temp_dir.h>
#include <tests/sim/sim_test.h>

#include <cstdlib>
#include <fstream>
#include <string>
#include <thread>
#include <vector>

namespace {
    using sim_test::with_dir;

    // --- the interfaces -----------------------------------------------------

    struct Interfaces {
        size_t count = 0;
        string name;
        bool one_network = false;   // the machine's address, prefix 0
        bool up = false, multicast = false, loopback = true;
        string by_index;
        size_t chosen = 0;          // what the mDNS responder chooses
        bool chosen_address = false;
        string failure;
    };

    async::task<> read_interfaces(tracked_ptr<Interfaces> got, net::ip_address address) {
        auto all = net::interfaces();
        if (!all) {
            got->failure = all.error().message();
            co_return;
        }
        got->count = all->size();
        if (!all->empty()) {
            const auto& i = (*all)[0];
            got->name = i.name;
            got->up = i.up;
            got->multicast = i.multicast;
            got->loopback = i.loopback;
            got->one_network = i.addresses.size() == 1 && i.addresses[0] == net::ip_network(address, 0);
        }
        auto byi = net::interface_by_index(1);
        got->by_index = byi ? byi->name : string();
        auto chosen = net::detail::mdns_choose(net::detail::MdnsSettings{});
        got->chosen = chosen.size();
        got->chosen_address = chosen.size() == 1 && chosen[0].addresses.size() == 1 && chosen[0].addresses[0].address() == address;
    }

    async::task<> interfaces_on_a_machine(sim::world w, net::ip_address address, tracked_ptr<Interfaces> got) {
        auto m = w.add_machine("m", sim::machine_options{.address = address});
        co_await m.run(read_interfaces(got, address));
    }

    // The count a thread outside the run reads while the run goes on (plain
    // data, pitfall 11)
    async::task<> interfaces_from_a_thread(sim::world w, size_t* outside) {
        (void)w.add_machine("m", sim::machine_options{.address = net::ip_address("10.0.0.7")});
        std::thread t([outside] {
            auto all = net::interfaces();
            *outside = all ? all->size() : 0;
        });
        t.join();
        co_return;
    }

    size_t real_interfaces() {
        auto all = net::interfaces();
        return all ? all->size() : 0;
    }
}

// In a run: one interface, the machine's simulated address, by which the
// mDNS responder chooses and decides; before, the real machine's list
TEST(SimMachineReads_Tests, TheInterfacesAreTheMachinesSimulatedAddress) {
    const net::ip_address address("10.0.0.7");
    tracked_ptr<Interfaces> got = make_tracked<Interfaces>();
    auto r = sim::run(1, [got, address](sim::world w) { return interfaces_on_a_machine(w, address, got); },
                      with_dir(sim::options{.faults = fault::none, .check_determinism = true}));
    ASSERT_TRUE(r) << r.error().message();
    EXPECT_EQ(got->failure, string()) << got->failure;
    EXPECT_EQ(got->count, 1u);
    EXPECT_EQ(got->name, string("sim0"));
    EXPECT_TRUE(got->one_network);
    EXPECT_TRUE(got->up);
    EXPECT_TRUE(got->multicast);
    EXPECT_FALSE(got->loopback);
    EXPECT_EQ(got->by_index, string("sim0"));
    EXPECT_EQ(got->chosen, 1u);
    EXPECT_TRUE(got->chosen_address);
}

// Outside a run, and on a thread outside the run while it goes on, the
// real machine's list (it holds a loopback interface at least, which a run's
// never does)
TEST(SimMachineReads_Tests, OutsideTheRunTheInterfacesAreTheRealMachines) {
    const size_t real = real_interfaces();
    ASSERT_GE(real, 1u);
    auto all = net::interfaces();
    ASSERT_TRUE(all);
    bool loopback = false;
    for (const auto& i : *all) {
        loopback = loopback || i.loopback;
    }
    EXPECT_TRUE(loopback);
    size_t outside = 0;
    auto r = sim::run(2, [&outside](sim::world w) { return interfaces_from_a_thread(w, &outside); }, with_dir(sim::options{.faults = fault::none}));
    ASSERT_TRUE(r) << r.error().message();
    EXPECT_EQ(outside, real);
}

namespace {
    // --- the home directory -------------------------------------------------

    struct Home {
        string home;            // home_dir, or its error's text
        bool missing = false;   // home_dir answered no_such_file_or_directory
        string tilde;           // ssh: IdentityFile ~/.ssh/k
        string d;               // ssh: IdentityFile %d/k
        string i;               // ssh: IdentityFile /k/%i
        string u;               // ssh: IdentityFile /k/%u
        string loaded;          // ssh: config::load(), ~/.ssh/config of the home, Match localuser of the account
        string failure;
    };

    async::task<> read_home(tracked_ptr<Home> got) {
        auto h = io::home_dir();
        if (h) {
            got->home = *h;
        } else {
            got->missing = h.error().code() == std::errc::no_such_file_or_directory;
        }
        auto cfg = net::ssh::config::parse("Host h\n  IdentityFile ~/.ssh/k\n  IdentityFile %d/k\n  IdentityFile /k/%i\n  IdentityFile /k/%u\n");
        if (!cfg) {
            got->failure = string("parse");
            co_return;
        }
        auto r = cfg->resolve("h");
        if (!r || r->identity_files.size() != 4) {
            got->failure = string("resolve");
            co_return;
        }
        got->tilde = r->identity_files[0];
        got->d = r->identity_files[1];
        got->i = r->identity_files[2];
        got->u = r->identity_files[3];
        if (h) {
            const std::string dir = std::string(h->as_string_view()) + "/.ssh";
            (void)io::mkdir_all(dir);
            (void)io::write_file(dir + "/config", "Match localuser sim\n  Port 2201\nMatch localuser nohome\n  Port 2202\nHost *\n  Port 22\n");
            got->loaded = string("none");
            if (auto loaded = net::ssh::config::load()) {
                if (auto lr = loaded->resolve("x")) {
                    got->loaded = string(std::to_string(lr->port));
                }
            }
        }
    }

    async::task<> home_on_three_machines(sim::world w, tracked_ptr<Home> with, tracked_ptr<Home> account, tracked_ptr<Home> without) {
        auto a = w.add_machine("a", sim::machine_options{.environment = {{string("HOME"), string("/machine-home")}}});
        auto b = w.add_machine("b", sim::machine_options{});
        auto c = w.add_machine("c", sim::machine_options{.users = {io::user{.uid = 7, .gid = 7, .name = string("nohome")}}});
        co_await a.run(read_home(with));
        co_await b.run(read_home(account));
        co_await c.run(read_home(without));
    }

    async::task<> home_from_a_thread(sim::world w, std::string* outside) {
        (void)w.add_machine("b", sim::machine_options{});
        std::thread t([outside] {
            auto h = io::home_dir();
            *outside = h ? std::string(h->as_string_view()) : std::string("(none)");
        });
        t.join();
        co_return;
    }
}

// In a run: the machine's HOME, through which ssh's configuration expands
// `~` and %d; a machine given none, its account's home (the default
// account's /home/sim, DESIGN 1585); an account without a home, none (the
// error), never the account of the process the run runs in. %i and %u, the
// user id and name, are the machine's account's (before, %i read the
// process's id: renewed by package 1585)
TEST(SimMachineReads_Tests, TheHomeIsTheMachinesHomeOrNone) {
    tracked_ptr<Home> with = make_tracked<Home>(), account = make_tracked<Home>(), without = make_tracked<Home>();
    auto r = sim::run(3, [with, account, without](sim::world w) { return home_on_three_machines(w, with, account, without); },
                      with_dir(sim::options{.faults = fault::none, .check_determinism = true}));
    ASSERT_TRUE(r) << r.error().message();
    EXPECT_EQ(with->failure, string());
    EXPECT_EQ(with->home, string("/machine-home"));
    EXPECT_EQ(with->tilde, string("/machine-home/.ssh/k"));
    EXPECT_EQ(with->d, string("/machine-home/k"));
    EXPECT_EQ(with->i, string("/k/1000"));
    EXPECT_EQ(with->u, string("/k/sim"));
    EXPECT_EQ(with->loaded, string("2201"));   // /machine-home/.ssh/config, Match localuser sim
    EXPECT_EQ(account->failure, string());
    EXPECT_EQ(account->home, string("/home/sim"));
    EXPECT_EQ(account->tilde, string("/home/sim/.ssh/k"));
    EXPECT_EQ(account->d, string("/home/sim/k"));
    EXPECT_EQ(account->loaded, string("2201"));
    EXPECT_EQ(account->i, string("/k/1000"));
    EXPECT_EQ(without->failure, string());
    EXPECT_TRUE(without->missing) << without->home;
    EXPECT_EQ(without->tilde, string("/.ssh/k"));   // no home: `~` expands to nothing, as outside a run with none
    EXPECT_EQ(without->d, string("/k"));
    EXPECT_EQ(without->i, string("/k/7"));
    EXPECT_EQ(without->u, string("/k/nohome"));
}

// Outside a run, and on a thread outside the run while it goes on, the
// process's HOME as before
TEST(SimMachineReads_Tests, OutsideTheRunTheHomeIsTheProcesss) {
    const char* home = std::getenv("HOME");
    if (!home || !*home) {
        GTEST_SKIP() << "the process has no HOME";
    }
    auto h = io::home_dir();
    ASSERT_TRUE(h);
    EXPECT_EQ(std::string(h->as_string_view()), std::string(home));
    std::string outside;
    auto r = sim::run(4, [&outside](sim::world w) { return home_from_a_thread(w, &outside); }, with_dir(sim::options{.faults = fault::none}));
    ASSERT_TRUE(r) << r.error().message();
    EXPECT_EQ(outside, std::string(home));
}

namespace {
    // --- resolv.conf ----------------------------------------------------------

    struct Resolver {
        size_t servers = 0;
        string first;   // the first server
        bool default_servers = false;
        string search;  // the first search domain
        size_t searches = 0;
    };

    void take(Resolver& got, const net::detail::ResolvConf& c) {
        got.servers = c.servers.size();
        got.first = c.servers.empty() ? string() : c.servers[0].to_string();
        got.default_servers = c.default_servers;
        got.searches = c.search.size();
        got.search = c.search.empty() ? string() : string(c.search[0]);
    }

    // The machine's file written at the cache's path (the machine's disk),
    // then a lookup's configuration taken
    async::task<> resolver_on(string text, tracked_ptr<Resolver> got) {
        auto& cache = net::detail::resolv_conf_cache();
        const std::string path = cache.path();
        if (!text.empty()) {
            (void)io::mkdir_all(path.substr(0, path.rfind('/')));
            (void)io::write_file(path, text.as_string_view());
        }
        take(*got, *cache.get());
        co_return;
    }

    async::task<> resolvers_of_two_machines(sim::world w, tracked_ptr<Resolver> a, tracked_ptr<Resolver> b, tracked_ptr<Resolver> again) {
        auto ma = w.add_machine("a", sim::machine_options{.hostname = string("a.one.test")});
        auto mb = w.add_machine("b", sim::machine_options{.hostname = string("b.two.test")});
        co_await ma.run(resolver_on(string("nameserver 10.0.0.53\nsearch a.sim.test\n"), a));
        co_await mb.run(resolver_on(string(), b));
        co_await ma.run(resolver_on(string(), again));
    }

    async::task<> resolver_of_one_machine(sim::world w, string text, tracked_ptr<Resolver> got) {
        auto m = w.add_machine("a", sim::machine_options{});
        co_await m.run(resolver_on(text, got));
    }

    async::task<> resolver_from_a_thread(sim::world w, std::string* outside) {
        auto m = w.add_machine("a", sim::machine_options{});
        co_await m.run(resolver_on(string("nameserver 10.0.0.53\n"), make_tracked<Resolver>()));
        std::thread t([outside] {
            auto c = net::detail::resolv_conf_cache().get();
            *outside = c->servers.empty() ? std::string() : std::string(c->servers[0].to_string().as_string_view());
        });
        t.join();
        co_return;
    }

    // The process's file for the test, put back at its end
    struct ProcessFile {
        sgcl_test::TempDir dir{"sgcl-sim-resolv-machine"};
        std::string previous;

        ProcessFile() {
            auto& cache = net::detail::resolv_conf_cache();
            previous = cache.path();
            const std::string path = (dir / "resolv.conf").string();
            std::ofstream(path, std::ios::trunc) << "nameserver 10.0.0.9\nsearch real.test\n";
            cache.set_path(path);
        }

        ~ProcessFile() {
            net::detail::resolv_conf_cache().set_path(previous);
        }
    };
}

// In a run: the file of the machine's disk (a's), or none (b's: the local
// servers, the search list of its host name's domain), each machine's own;
// before, the real file system's file served every machine. Expected values
// by hand from resolv.conf(5): a nameserver line's address at port 53, the
// search line's domain rooted; no nameserver line: the local machine's
// 127.0.0.1 and ::1; no search line: the domain after the host name's
// first dot
TEST(SimMachineReads_Tests, TheResolverIsTheMachinesFileOrNone) {
    ProcessFile process;
    tracked_ptr<Resolver> a = make_tracked<Resolver>(), b = make_tracked<Resolver>(), again = make_tracked<Resolver>();
    auto r = sim::run(5, [a, b, again](sim::world w) { return resolvers_of_two_machines(w, a, b, again); },
                      with_dir(sim::options{.faults = fault::none, .check_determinism = true}));
    ASSERT_TRUE(r) << r.error().message();
    EXPECT_EQ(a->servers, 1u);
    EXPECT_EQ(a->first, string("10.0.0.53:53"));
    EXPECT_FALSE(a->default_servers);
    EXPECT_EQ(a->search, string("a.sim.test."));
    EXPECT_EQ(b->servers, 2u);
    EXPECT_EQ(b->first, string("127.0.0.1:53"));
    EXPECT_TRUE(b->default_servers);
    EXPECT_EQ(b->search, string("two.test."));
    EXPECT_EQ(again->first, string("10.0.0.53:53"));
    EXPECT_EQ(again->search, string("a.sim.test."));
}

// A machine's file past the 64 KiB the reader takes: the line the bound
// cuts is not taken (DESIGN 1582). 65 517 bytes before the last line put
// the bound inside "nameserver 10.0.0.123" after "10.0.0.1", which the old
// reader took as a second server
TEST(SimMachineReads_Tests, TheLineTheBoundCutsIsNotTaken) {
    ProcessFile process;
    std::string text = "nameserver 10.0.0.7\n";
    while (text.size() < 65400) {
        text += "#" + std::string(98, 'x') + "\n";
    }
    text += "#" + std::string(65517 - text.size() - 2, 'x') + "\n";
    ASSERT_EQ(text.size(), 65517u);
    text += "nameserver 10.0.0.123\n";
    tracked_ptr<Resolver> a = make_tracked<Resolver>();
    const string machine_text(text);
    auto r = sim::run(7, [a, machine_text](sim::world w) { return resolver_of_one_machine(w, machine_text, a); },
                      with_dir(sim::options{.faults = fault::none}));
    ASSERT_TRUE(r) << r.error().message();
    EXPECT_EQ(a->servers, 1u);
    EXPECT_EQ(a->first, string("10.0.0.7:53"));
}

// Outside a run, after it, and on a thread outside the run while it goes
// on: the process's file, never a machine's
TEST(SimMachineReads_Tests, OutsideTheRunTheResolverIsTheProcesssFile) {
    ProcessFile process;
    std::string outside;
    auto r = sim::run(6, [&outside](sim::world w) { return resolver_from_a_thread(w, &outside); }, with_dir(sim::options{.faults = fault::none}));
    ASSERT_TRUE(r) << r.error().message();
    EXPECT_EQ(outside, std::string("10.0.0.9:53"));
    Resolver after;
    take(after, *net::detail::resolv_conf_cache().get());
    EXPECT_EQ(after.first, string("10.0.0.9:53"));
    EXPECT_EQ(after.search, string("real.test."));
}

namespace {
    // --- the directories of the home, and a zone's interface ------------------

    struct Dirs {
        string data;                    // data_dir, or its error's text
        string runtime;                 // runtime_dir with the machine's XDG_RUNTIME_DIR
        bool runtime_missing = false;   // runtime_dir without one: no_such_file_or_directory
        uint32_t named = 99;            // the zone's index of fe80::1%sim0, the machine's interface
        uint32_t other = 99;            // ... of fe80::1%lo0, which the machine has not
        uint32_t numbered = 99;         // ... of fe80::1%4, a number as it stands
    };

    async::task<> read_dirs(tracked_ptr<Dirs> got) {
        auto d = io::data_dir();
        got->data = d ? *d : d.error().message();
        auto r = io::runtime_dir();
        if (r) {
            got->runtime = *r;
        } else {
            got->runtime_missing = r.error().code() == std::errc::no_such_file_or_directory;
        }
        got->named = net::detail::scope_of(net::ip_address("fe80::1%sim0"));
        got->other = net::detail::scope_of(net::ip_address("fe80::1%lo0"));
        got->numbered = net::detail::scope_of(net::ip_address("fe80::1%4"));
        co_return;
    }

    async::task<> dirs_on_two_machines(sim::world w, tracked_ptr<Dirs> with, tracked_ptr<Dirs> without) {
        auto a = w.add_machine("a", sim::machine_options{.environment = {{string("HOME"), string("/machine-home")},
                                                                          {string("XDG_RUNTIME_DIR"), string("/run/user/1000")}}});
        auto b = w.add_machine("b", sim::machine_options{});
        co_await a.run(read_dirs(with));
        co_await b.run(read_dirs(without));
    }
}

// In a run, on its thread (DESIGN 1585): the directories under the home are
// the machine's on every platform (macOS's data_dir went past home_dir to
// the process's HOME), runtime_dir is the machine's XDG_RUNTIME_DIR or none,
// as on Linux (macOS's answered the per-user directory of the account that
// started the test), and a zone's name is looked up among the machine's
// interfaces (the host's before: sim0, the machine's one interface, was no
// interface, and the host's lo0 was one). Expected values by hand: macOS's
// data directory is "~/Library/Application Support" (sysdir's user domain),
// the XDG Base Directory specification's default "$HOME/.local/share"; the
// machine's interface sim0 has the index 1
TEST(SimMachineReads_Tests, TheHomesDirectoriesAndTheZonesAreTheMachines) {
    tracked_ptr<Dirs> with = make_tracked<Dirs>(), without = make_tracked<Dirs>();
    auto r = sim::run(8, [with, without](sim::world w) { return dirs_on_two_machines(w, with, without); },
                      with_dir(sim::options{.faults = fault::none, .check_determinism = true}));
    ASSERT_TRUE(r) << r.error().message();
#if defined(__APPLE__)
    EXPECT_EQ(with->data, string("/machine-home/Library/Application Support"));
#elif !defined(_WIN32)
    EXPECT_EQ(with->data, string("/machine-home/.local/share"));
#endif
#if !defined(_WIN32)
    EXPECT_EQ(with->runtime, string("/run/user/1000"));
    EXPECT_TRUE(without->runtime_missing) << without->runtime;
#endif
    EXPECT_EQ(with->named, 1u);
    EXPECT_EQ(with->other, 0u);
    EXPECT_EQ(with->numbered, 4u);
}

namespace {
    // --- the system's roots ----------------------------------------------------

    namespace x509 = sgcl::crypto::x509;

    // A CA of the test's own and a leaf it issued, made outside the run; the
    // time of the verification is the real one, read here (the run's clock
    // stands elsewhere)
    struct Pki {
        crypto::p256::private_key ca_key = crypto::p256::private_key::generate();
        x509::certificate ca = value_of(x509::create_certificate({.common_name = "Sim Root", .is_ca = true}, ca_key));
        crypto::p256::private_key leaf_key = crypto::p256::private_key::generate();
        x509::certificate leaf = value_of(x509::create_certificate({.common_name = "leaf.sim.test", .dns_names = {string("leaf.sim.test")}},
                                                                   leaf_key.public_key().to_pkix_der(), ca, ca_key));
        string pem = encoding::pem(string("CERTIFICATE"), vector<byte>(ca.raw().begin(), ca.raw().end())).to_string();
        time::datetime at = time::now();
    };

    // What the roots answered: on machine a, whose SSL_CERT_FILE names a file
    // of its disk holding the CA; on machine b, which has no roots; and on a
    // thread outside the run, after a's reads (plain data, pitfall 11)
    struct Roots {
        bool written = false;          // the CA's file on a's disk
        size_t a_size = 0;
        bool a_has_ca = false;
        bool a_async_has_ca = false;   // async_system, its read on the blocking pool
        string async_error;
        bool a_verified = false;       // the leaf verified with no roots given
        bool b_none = false;           // system() on b: errc::unsupported
        bool b_verify_none = false;    // the leaf's verification on b: errc::unsupported
        bool outside_ok = false;
        size_t outside_size = 0;
        bool outside_has_ca = true;
    };

    x509::verify_options leaf_options(const Pki& p) {
        x509::verify_options o;
        o.dns_name = "leaf.sim.test";
        o.time = p.at;
        return o;
    }

    async::task<> roots_of_a(tracked_ptr<Pki> pki, tracked_ptr<Roots> got) {
        got->written = bool(io::write_file("/tmp/roots.pem", pki->pem));
        auto pool = x509::certificate_pool::system();
        got->a_size = pool ? pool->size() : 0;
        got->a_has_ca = pool && pool->contains(pki->ca);
        auto again = co_await x509::certificate_pool::async_system();
        got->a_async_has_ca = again && again->contains(pki->ca);
        got->async_error = again ? string() : again.error().message();
        got->a_verified = bool(pki->leaf.verify(leaf_options(*pki)));
    }

    async::task<> roots_of_b(tracked_ptr<Pki> pki, tracked_ptr<Roots> got) {
        auto pool = x509::certificate_pool::system();
        got->b_none = !pool && pool.error().code() == crypto::errc::unsupported;
        auto v = pki->leaf.verify(leaf_options(*pki));
        got->b_verify_none = !v && v.error().code() == crypto::errc::unsupported;
        co_return;
    }

    async::task<> roots_in_a_run(sim::world w, tracked_ptr<Pki> pki, tracked_ptr<Roots> got) {
        auto a = w.add_machine("a", sim::machine_options{.environment = {{string("SSL_CERT_FILE"), string("/tmp/roots.pem")}}});
        auto b = w.add_machine("b", sim::machine_options{});
        co_await a.run(roots_of_a(pki, got));
        co_await b.run(roots_of_b(pki, got));
        // then a thread outside the run, the CA's bytes handed over as plain data
        std::vector<uint8_t> der(reinterpret_cast<const uint8_t*>(pki->ca.raw().data()),
                                 reinterpret_cast<const uint8_t*>(pki->ca.raw().data()) + pki->ca.raw().size());
        bool ok = false, has = true;
        size_t size = 0;
        std::thread t([&der, &ok, &has, &size] {
            auto pool = x509::certificate_pool::system();
            ok = bool(pool);
            size = pool ? pool->size() : 0;
            auto ca = x509::certificate::parse(span<const byte>(reinterpret_cast<const byte*>(der.data()), der.size()));
            has = pool && ca && pool->contains(*ca);
        });
        t.join();
        got->outside_ok = ok;
        got->outside_size = size;
        got->outside_has_ca = has;
    }
}

// The system's roots in a run, on its thread (DESIGN 1585): read from the
// machine's disk at each use (SSL_CERT_FILE and SSL_CERT_DIR of the
// machine's environment, else the paths the file form reads), never the
// host's Keychain and its account's trust settings, and never kept for the
// process. Before, on macOS a machine without SSL_CERT_FILE read the
// host's Keychain, and on every platform the first load, a run's included,
// was kept for the process: a thread outside the run, after it, was
// answered the run's machine's roots, and machine b, which has none, a's.
// The order is the test's: the run reads first, then a thread outside it;
// the process's roots, read by this thread after the run, are what that
// thread was answered
TEST(SimMachineReads_Tests, TheSystemRootsOfARunAreTheMachinesFiles) {
    tracked_ptr<Pki> pki = make_tracked<Pki>();
    tracked_ptr<Roots> got = make_tracked<Roots>();
    const uint64_t keychain_before = x509::detail::keychain_reads_in_a_run.load();
    auto r = sim::run(9, [pki, got](sim::world w) { return roots_in_a_run(w, pki, got); }, with_dir(sim::options{.faults = fault::none}));
    ASSERT_TRUE(r) << r.error().message();
    EXPECT_EQ(x509::detail::keychain_reads_in_a_run.load(), keychain_before);
    ASSERT_TRUE(got->written);
    EXPECT_EQ(got->a_size, 1u);
    EXPECT_TRUE(got->a_has_ca);
    EXPECT_TRUE(got->a_async_has_ca) << got->async_error;
    EXPECT_TRUE(got->a_verified);
    EXPECT_TRUE(got->b_none);
    EXPECT_TRUE(got->b_verify_none);
    EXPECT_FALSE(got->outside_has_ca);
    auto process = x509::certificate_pool::system();
    EXPECT_EQ(bool(process), got->outside_ok);
    EXPECT_EQ(process ? process->size() : 0, got->outside_size);
    EXPECT_FALSE(process && process->contains(pki->ca));
}
