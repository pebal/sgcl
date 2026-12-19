//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The sends of the mDNS engine and the engine's lock (DESIGN 1509), on the
// loopback interface alone: no wake under the lock that ~BrowserState and
// ~ResponderState take in a sweep. Each test runs in a child of its own
// (EXPECT_EXIT), whose hub is empty; the helpers are those of
// tests/net/mdns.cpp, kept apart so that this file builds over the code
// before the change too (its old-code run)
#include <tests/types.h>
#include <src/net/detail/mdns_engine.h>
#include <src/net/detail/mdns_message.h>
#include <src/net/detail/dns_message.h>
#include <src/net/mdns_state.h>
#include <sgcl/net/mdns.h>
#include <sgcl/net/net.h>

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <thread>
#include <unistd.h>
#include <vector>

namespace {
    using namespace std::chrono_literals;
    namespace nd = sgcl::net::detail;
    using sgcl::net::mdns;
    namespace dns_sd = sgcl::net::dns_sd;

    std::string str(const sgcl::string& s) {
        return std::string(s.as_string_view());
    }

    net::network_interface loopback() {
        auto all = net::interfaces();
        EXPECT_TRUE(all.has_value());
        for (auto& i : *all) {
            if (i.loopback && i.up && i.multicast) {
                return i;
            }
        }
        ADD_FAILURE() << "no loopback interface able to multicast";
        return {};
    }

    // The default timeout a net for an answer that never comes, not a measure
    mdns::options on_loopback() {
        mdns::options o;
        o.interfaces.push_back(loopback());
        o.timeout = 30000ms;
        return o;
    }

    // A name of this run's own: two runs at once and the system's responder never share one
    std::string unique(const std::string& base) {
        static std::atomic<int> n{0};
        return base + "-" + std::to_string(::getpid()) + "-" + std::to_string(n++);
    }

    nd::DnsName wire(const std::string& text) {
        nd::DnsName n;
        EXPECT_TRUE(nd::dns_name_from_text(text, n)) << text;
        return n;
    }

    // A peer of the test's on the loopback's group at 5353: raw messages
    // sent, as another host's responder would
    struct Peer {
        net::udp::socket s;
        net::endpoint group;

        Peer() {
            auto made = net::udp::listen_multicast("224.0.0.251:5353", loopback());
            EXPECT_TRUE(made.has_value()) << (made ? "" : str(made.error().message()));
            s = *made;
            (void)s.set_multicast_ttl(255);
            group = net::endpoint(net::ip_address::v4(224, 0, 0, 251), 5353);
        }

        ~Peer() {
            (void)s.close();
        }

        void send(const std::vector<uint8_t>& m) {
            auto r = s.send_to(std::as_bytes(std::span(m)), group);
            EXPECT_TRUE(r.has_value());
        }
    };

    std::vector<uint8_t> message(uint16_t id, uint16_t flags, const std::vector<nd::MdnsQuestion>& qs, const std::vector<nd::MdnsRecord>& answers) {
        std::vector<uint8_t> buf(9000);
        nd::MdnsWriter w(buf.data(), buf.size(), id, flags);
        for (auto& q : qs) {
            EXPECT_TRUE(w.question(q.name, q.type, q.unicast));
        }
        for (auto& r : answers) {
            EXPECT_TRUE(w.record(0, r, r.ttl, r.unique && (flags & nd::DnsFlagResponse)));
        }
        buf.resize(w.finish());
        return buf;
    }

    nd::MdnsRecord a_record(const std::string& name, uint8_t last, uint32_t ttl = 120) {
        nd::MdnsRecord r;
        r.name = wire(name);
        r.type = nd::dns_type::a;
        r.unique = true;
        r.ttl = ttl;
        r.rdata = std::string{char(10), char(99), char(0), char(last)};
        return r;
    }

    nd::MdnsRecord ptr_record(const std::string& owner, const std::string& target, uint32_t ttl = 4500) {
        nd::MdnsRecord r;
        r.name = wire(owner);
        r.type = nd::dns_type::ptr;
        r.ttl = ttl;
        nd::mdns_append_name(r.rdata, wire(target));
        return r;
    }

    std::optional<dns_sd::event> next_event(const dns_sd::browser& b, std::chrono::milliseconds wait = 30000ms) {
        async::stop_source stop;
        stop.stop_after(wait);
        auto e = b.async_next(stop.token()).wait();
        if (!e) {
            return std::nullopt;
        }
        return *e;
    }

    std::atomic<int> hook_collections{0};

    // A browser made on a thread of its own and held by a root alone until
    // the hook lets go of it: then reachable from nothing, and the
    // collection the hook runs is the one that finds it
    struct HeldBrowser {
        dns_sd::browser b;
    };

    sgcl::root_ptr<HeldBrowser>* held_browser = nullptr;

    // The collection an allocation at the memory ceiling would force, on a
    // thread of its own with a net of 20 s; held up by a lock, the child
    // ends with 3. The net is shorter than the tests' own waits (30 s), so
    // a collection held up ends the child here, never at their check
    void collect_or_end() {
        if (held_browser) {
            held_browser->reset();   // the browser dropped unclosed: its state waits for this collection's sweep
        }
        std::atomic<bool> done{false};
        std::thread t([&done] {
            sgcl::collector::force_collect(true);
            done = true;
        });
        for (int i = 0; i < 2000 && !done.load(); ++i) {
            std::this_thread::sleep_for(10ms);
        }
        if (!done.load()) {
            std::fprintf(stderr, "a collection held up by a lock of mDNS\n");
            std::_Exit(3);   // the collector's thread waits for the lock for good: no way back
        }
        t.join();
        hook_collections.fetch_add(1);
    }

    // A browse made on a thread of its own, held until the hook drops it
    void browse_and_hold(const mdns::options& o, const std::string& type) {
        held_browser = new sgcl::root_ptr<HeldBrowser>();   // a child's: it ends with _Exit
        std::thread([&o, &type] {
            auto b = dns_sd::browse(sgcl::string(type), o);
            if (!b) {
                std::_Exit(5);
            }
            auto h = make_tracked<HeldBrowser>();
            h->b = *b;
            *held_browser = std::move(h);
        }).join();
    }

    // The users of the hub's engine of the settings, read through an
    // acquire of its own, which the count leaves out
    struct EngineCount {
        int users = -1;
    };

    EngineCount engine_count(const mdns::options& o) {
        EngineCount out;
        auto e = nd::mdns_acquire(nd::mdns_settings(o.interfaces, o.ipv4, o.ipv6));
        if (!e) {
            return out;
        }
        {
            std::lock_guard lock(nd::mdns_hub().m);
            out.users = (*e)->users - 1;
        }
        nd::mdns_release(*e);
        return out;
    }
}

// The engine's sends into channels (DESIGN 1509): a response's records
// queued into the inboxes that want them, the expiries' removals, an
// entry's conflict, each woke its reader or its task under the engine's
// lock, which ~BrowserState and ~ResponderState take in a sweep. A send may
// make managed memory (a receiver put back on the waiters' list, a node; a
// wake from a thread that is no worker, a node of the scheduler's queue):
// at the memory ceiling the collection it waits for sweeps a dropped
// browser or responder, which waits for the lock. The wakes come after the
// lock now (nd::MdnsPokes): the hook (nd::mdns_poke_test_hook) stands where
// they are sent, and its collection goes through. On the base the sends lay
// under the lock (the old code's run: the hook placed there, the child
// ended with 3)
namespace {
    // A responder made on a thread of its own and held by a root alone
    // until the hook lets go of it, as a browser above
    struct HeldResponder {
        mdns::responder r;
    };

    sgcl::root_ptr<HeldResponder>* held_responder = nullptr;

    void drop_responder_and_collect() {
        if (held_responder) {
            held_responder->reset();   // the responder dropped unclosed: its state waits for this collection's sweep
        }
        collect_or_end();
    }
}

// A response with a record a live browser and a dropped one want: its
// change queued into both inboxes under the engine's lock, the readers
// woken after it
TEST(NetMdnsSweep_Tests, AResponsesWakesComeAfterTheEnginesLock) {
    GTEST_FLAG_SET(death_test_style, "threadsafe");
    EXPECT_EXIT(
        {
            auto o = on_loopback();
            o.ipv6 = false;
            std::string type = "_" + std::to_string(::getpid() % 100000) + "k._tcp";
            std::string owner = type + ".local.";
            auto kept = dns_sd::browse(sgcl::string(type), o);
            browse_and_hold(o, type);
            if (!kept || engine_count(o).users != 2) {
                std::_Exit(4);
            }
            Peer peer;
            nd::mdns_poke_test_hook.store(&collect_or_end);
            peer.send(message(0, nd::DnsFlagResponse, {}, {ptr_record(owner, "Woken." + owner)}));
            auto ev = next_event(*kept);
            nd::mdns_poke_test_hook.store(nullptr);
            if (!ev || !ev->added || str(ev->name) != "Woken" || hook_collections.load() < 1 || engine_count(o).users != 1) {
                std::fprintf(stderr, "event %d collections %d\n", ev ? 1 : 0, hook_collections.load());
                std::_Exit(6);   // the change told, and the dropped browser let go of its engine in the hook's sweep
            }
            kept->close();
            std::_Exit(0);
        },
        ::testing::ExitedWithCode(0), "");
}

// A record of a second's TTL, past it: the engine's timer tells both
// inboxes of its removal under the lock, the readers woken after it
TEST(NetMdnsSweep_Tests, AnExpirysWakesComeAfterTheEnginesLock) {
    GTEST_FLAG_SET(death_test_style, "threadsafe");
    EXPECT_EXIT(
        {
            auto o = on_loopback();
            o.ipv6 = false;
            std::string type = "_" + std::to_string(::getpid() % 100000) + "x._tcp";
            std::string owner = type + ".local.";
            auto kept = dns_sd::browse(sgcl::string(type), o);
            browse_and_hold(o, type);
            if (!kept || engine_count(o).users != 2) {
                std::_Exit(4);
            }
            Peer peer;
            peer.send(message(0, nd::DnsFlagResponse, {}, {ptr_record(owner, "Brief." + owner, 1)}));
            auto added = next_event(*kept);
            if (!added || !added->added) {
                std::_Exit(5);
            }
            nd::mdns_poke_test_hook.store(&collect_or_end);   // the removal's wakes, a second later
            auto gone = next_event(*kept);
            nd::mdns_poke_test_hook.store(nullptr);
            if (!gone || gone->added || hook_collections.load() < 1 || engine_count(o).users != 1) {
                std::fprintf(stderr, "event %d collections %d\n", gone ? 1 : 0, hook_collections.load());
                std::_Exit(6);
            }
            kept->close();
            std::_Exit(0);
        },
        ::testing::ExitedWithCode(0), "");
}

// A response that conflicts with a responder's host name: the conflict told
// to the entry under the engine's lock, its task woken after it; the hook's
// collection sweeps the dropped responder, whose stop takes the lock
TEST(NetMdnsSweep_Tests, AConflictsWakeComesAfterTheEnginesLock) {
    GTEST_FLAG_SET(death_test_style, "threadsafe");
    EXPECT_EXIT(
        {
            std::string host = unique("sgcl-poke");
            std::string fqdn = host + ".local.";
            held_responder = new sgcl::root_ptr<HeldResponder>();   // a child's: it ends with _Exit
            std::thread([&host] {
                auto o = on_loopback();
                o.ipv6 = false;
                o.host = sgcl::string(host);
                auto r = mdns::responder::start(o);
                if (!r) {
                    std::_Exit(5);
                }
                auto h = make_tracked<HeldResponder>();
                h->r = *r;
                *held_responder = std::move(h);
            }).join();
            Peer peer;
            nd::mdns_poke_test_hook.store(&drop_responder_and_collect);
            for (int i = 0; i < 300 && hook_collections.load() == 0; ++i) {   // a net of 30 s: sent again until the reader took one
                peer.send(message(0, nd::DnsFlagResponse | nd::DnsFlagAuthoritative, {}, {a_record(fqdn, 77)}));
                std::this_thread::sleep_for(100ms);
            }
            nd::mdns_poke_test_hook.store(nullptr);
            if (hook_collections.load() < 1 || *held_responder) {
                std::fprintf(stderr, "collections %d\n", hook_collections.load());
                std::_Exit(6);
            }
            std::_Exit(0);
        },
        ::testing::ExitedWithCode(0), "");
}
