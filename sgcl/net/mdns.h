//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/io/error.h>
#include <sgcl/net/interface.h>
#include <sgcl/net/ip.h>
#include <sgcl/async/coroutine.h>
#include <sgcl/async/stop_token.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>

#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <string>
#include <string_view>
#include <vector>

namespace sgcl::inline v1::net {
    namespace detail {
        using namespace sgcl::detail;
        struct TxtAccess;
    }

    // DNS-based service discovery (RFC 6763) over multicast DNS: the
    // services of the link, found (browse, resolve, types) and published
    // (publish, mdns::responder). Its types first; its functions after
    // mdns, whose options and responder they take.
    namespace dns_sd {
        // A TXT record of DNS-SD (RFC 6763 §6): keys, each with a value or
        // alone (a boolean attribute, §6.4), in the order set. A key is
        // printable ASCII without '=', compared without regard to case; a
        // value any bytes; an entry, "key=value", at most 255 bytes. A key
        // set again keeps its place with the new value
        class txt_record {
        public:
            txt_record() noexcept = default;

            // Each pair a key and its value; invalid_argument as set
            SGCL_API txt_record(std::initializer_list<pair<string, string>> pairs);

            // The key with its value ("key=value"); invalid_argument for a
            // key that is empty, holds '=' or a byte outside 0x20-0x7E, and
            // for an entry past 255 bytes
            void set(string_view key, string_view value) {
                _set(key, string::concat(key, "=", value));
            }

            // The key alone: an attribute present with no value ("key")
            void set(const string& key) {
                _set(key, key);
            }

            bool contains(string_view key) const noexcept {
                return _find(key) != npos;
            }

            // The value; nullopt for a key not there and for a key alone
            SGCL_API optional<string> get(string_view key) const noexcept;

            // Whether the key was there
            SGCL_API bool remove(string_view key) noexcept;

            SGCL_INLINE_HOT size_t size() const noexcept {
                return _entries.size();
            }

            SGCL_INLINE_HOT bool empty() const noexcept {
                return _entries.empty();
            }

            // The keys in their order
            SGCL_API vector<string> keys() const noexcept;

            // The entries as the record carries them, "key=value" or "key"
            SGCL_INLINE_HOT const vector<string>& entries() const noexcept {
                return _entries;
            }

            friend bool operator==(const txt_record& a, const txt_record& b) noexcept {
                return a._entries == b._entries;
            }

        private:
            static constexpr size_t npos = size_t(-1);

            SGCL_API size_t _find(std::string_view key) const noexcept;

            SGCL_API void _set(std::string_view key, string entry);

            friend struct sgcl::net::detail::TxtAccess;

            vector<string> _entries;
        };

        // A service instance (RFC 6763 §4.1): its name ("Living Room"),
        // its type ("_http._tcp"), its domain ("local."), the host it runs
        // on and its port, its TXT record; to publish, its subtypes
        // ("_printer", §7.1); found, the host's addresses and the interface
        // it was seen on
        struct service {
            string name;
            string type;
            string domain;                  // empty: "local."
            string host;                    // "mymac.local."; to publish, empty: the responder's
            uint16_t port = 0;
            txt_record txt;
            vector<string> subtypes;
            vector<ip_address> addresses;
            uint32_t interface_index = 0;
        };

        // What a browse saw: an instance come or gone (its record expired,
        // or its goodbye)
        struct event {
            bool added = false;
            string name;
            string type;
            string domain;
            uint32_t interface_index = 0;
        };

        class browser;
    }

    namespace detail {
        struct TxtAccess {
            SGCL_API static void assign(dns_sd::txt_record& t, const std::vector<std::string>& entries) noexcept;
        };

        // A responder: its engine, its host entry, its services
        struct ResponderState;   // src/net/mdns_state.h (the library's alone)

        struct ResponderAccess;

        // A browse's state: its engine (shared), its inbox, the name browsed
        struct BrowserState;   // src/net/mdns_state.h (the library's alone)

        struct BrowserAccess;
    }

    // Multicast DNS (RFC 6762): names under .local answered by the hosts
    // of the link themselves. lookup asks for a host's addresses; the
    // responder answers for this one: its name, its addresses, the
    // services published on it. A structure of static functions and the
    // responder's handle, as dns is; the services themselves are dns_sd's.
    // A name under .local given to dns's lookups goes here too.
    struct mdns {
        // Which interfaces and families, how long a lookup waits, whether
        // its first query asks for unicast answers (QU, §5.4), and a
        // responder's host name
        struct options {
            vector<network_interface> interfaces;   // empty: every interface up and able to multicast, with an address (the loopback when there is no other)
            bool ipv4 = true;
            bool ipv6 = true;
            duration timeout = {};                  // a lookup's wait; zero: 2 s
            bool unicast_response = false;
            string host;                            // a responder's name ("mymac", ".local" added); empty: this machine's
        };

        // The addresses of a host of the link ("printer.local", or
        // "printer" with ".local" added): its A and AAAA records, by the
        // first answer; an IPv6 link-local address with the zone of the
        // interface it came on. net::errc::host_not_found when no host
        // answered within the timeout
        // `mdns::lookup(...)` on this thread, `co_await mdns::async_lookup(...)` in a task
        SGCL_API static expected<vector<ip_address>, io::error> lookup(const string& host);

        SGCL_API static expected<vector<ip_address>, io::error> lookup(const string& host, const options& o);

        SGCL_API static async::task<expected<vector<ip_address>, io::error>> async_lookup(const string& host, async::stop_token stop = {}) noexcept;

        SGCL_API static async::task<expected<vector<ip_address>, io::error>> async_lookup(const string& host, const options& o, async::stop_token stop = {}) noexcept;

        // A multicast DNS responder (RFC 6762 §6, §8, §9): sockets of its
        // own on the interfaces, the host's name probed for and announced
        // with the addresses of each interface, the services published on
        // it, every query answered; renamed on a conflict. A handle of one
        // word: copies are the same responder. close() says goodbye (the
        // records with TTL 0) and closes the sockets; a responder dropped
        // without it closes them when the collector finds it, silently
        class responder {
        public:
            responder() noexcept = default;   // none: every operation but operator bool and == throws std::logic_error

            // Started: the host's name probed for (a conflict renames it,
            // "mymac-2") and announced; waits for the probing, about a
            // second
            // `responder::start(...)` on this thread, `co_await responder::async_start(...)` in a task
            SGCL_API static expected<responder, io::error> start();

            SGCL_API static expected<responder, io::error> start(const options& o);

            SGCL_API static async::task<expected<responder, io::error>> async_start() noexcept;

            SGCL_API static async::task<expected<responder, io::error>> async_start(const options& o) noexcept;

            // The host's name as it is held now, absolute ("mymac.local.")
            SGCL_API string host_name() const;

            // A service published (its PTR, SRV, TXT, the type's PTR under
            // _services._dns-sd._udp, a PTR per subtype): probed for and
            // announced; its name, renamed on a conflict ("name (2)")
            // `publish(...)` on this thread, `co_await async_publish(...)` in a task
            SGCL_API expected<string, io::error> publish(const dns_sd::service& s) const;

            SGCL_API async::task<expected<string, io::error>> async_publish(const dns_sd::service& s) const;

            // A service published withdrawn, by its name (as publish gave
            // it) and type: its goodbye sent. False when none was published
            // `remove(...)` on this thread, `co_await async_remove(...)` in a task
            SGCL_INLINE_HOT bool remove(const string& name, const string& type) const {
                return async_remove(name, type).wait();
            }

            SGCL_API async::task<bool> async_remove(const string& name, const string& type) const;

            // The services published, each with its name as it is now
            SGCL_API vector<dns_sd::service> services() const;

            // Goodbye for every record, the sockets closed; a second close
            // does nothing
            // `close()` on this thread, `co_await async_close()` in a task
            SGCL_INLINE_HOT void close() const {
                async_close().wait();
            }

            SGCL_API async::task<void> async_close() const;

            SGCL_INLINE_HOT explicit operator bool() const noexcept {
                return (bool)_s;
            }

            SGCL_INLINE_HOT friend bool operator==(const responder& a, const responder& b) noexcept {
                return a._s == b._s;
            }

        private:
            friend struct detail::ResponderAccess;

            SGCL_INLINE_HOT explicit responder(const tracked_ptr<detail::ResponderState>& s) noexcept
            : _s(s) {
            }

            // The responder, or the logic_error of an empty handle: the
            // one test of every operation, before a task is made (DESIGN 1100)
            SGCL_API detail::ResponderState& _get() const;

            SGCL_API static async::task<expected<responder, io::error>> _co_start(options o) noexcept;

            SGCL_API static async::task<expected<string, io::error>> _co_publish(tracked_ptr<detail::ResponderState> st, dns_sd::service s) noexcept;

            SGCL_API static async::task<bool> _co_remove(tracked_ptr<detail::ResponderState> st, string name, string type) noexcept;

            SGCL_API static async::task<void> _co_close(tracked_ptr<detail::ResponderState> st) noexcept;

            tracked_ptr<detail::ResponderState> _s;
        };

    private:
        friend struct detail::ResponderAccess;

        SGCL_API static async::task<expected<vector<ip_address>, io::error>> _co_lookup(string host, options o, async::stop_token stop) noexcept;
    };

    namespace detail {
        struct ResponderAccess {
            static mdns::responder make(const tracked_ptr<ResponderState>& s) noexcept {
                return mdns::responder(s);
            }
        };
    }

    namespace dns_sd {
        // A browse (RFC 6763 §4): the instances of a service type as they
        // come and go, asked for again and again (RFC 6762 §5.2) for as
        // long as the browser is open. A handle of one word: copies are the
        // same browse. close() ends it; a browser dropped without it ends
        // when the collector finds it
        class browser {
        public:
            browser() noexcept = default;   // none: every operation but operator bool and == throws std::logic_error

            // The next instance come or gone, waited for; io::errc::closed
            // once closed
            // `next()` on this thread, `co_await async_next(...)` in a task
            SGCL_API expected<event, io::error> next() const;

            SGCL_API async::task<expected<event, io::error>> async_next(async::stop_token stop = {}) const;

            // Ended: no more queries, a wait in next ended with closed
            SGCL_API void close() const;

            SGCL_INLINE_HOT explicit operator bool() const noexcept {
                return (bool)_s;
            }

            SGCL_INLINE_HOT friend bool operator==(const browser& a, const browser& b) noexcept {
                return a._s == b._s;
            }

        private:
            friend struct sgcl::net::detail::BrowserAccess;

            SGCL_INLINE_HOT explicit browser(const tracked_ptr<detail::BrowserState>& s) noexcept
            : _s(s) {
            }

            SGCL_API static async::task<expected<event, io::error>> _co_next(tracked_ptr<detail::BrowserState> s, async::stop_token stop) noexcept;

            tracked_ptr<detail::BrowserState> _s;
        };
    }

    namespace detail {
        struct BrowserAccess {
            static dns_sd::browser make(const tracked_ptr<BrowserState>& s) noexcept {
                return dns_sd::browser(s);
            }
        };

        // A PTR's target, the instance, back as a service's name, type and domain
        SGCL_API async::task<expected<dns_sd::service, io::error>> dns_sd_resolve(string name, string type, mdns::options o, async::stop_token stop) noexcept;

        SGCL_API async::task<expected<vector<string>, io::error>> dns_sd_types(mdns::options o, async::stop_token stop) noexcept;

        SGCL_API async::task<expected<mdns::responder, io::error>> dns_sd_publish(dns_sd::service s, mdns::options o) noexcept;
    }

    namespace dns_sd {
        // Browses a service type ("_http._tcp", the domain local.; a
        // subtype "_printer._sub._http._tcp"; "_services._dns-sd._udp" for
        // the types themselves): the instances as events, those the cache
        // holds first. It never waits, so it has no task form
        SGCL_API expected<browser, io::error> browse(string_view type, const mdns::options& o = {}) noexcept;

        // An instance's host, port, TXT and the host's addresses (its SRV
        // and TXT, then the A and AAAA of the SRV's target): name "Living
        // Room", type "_http._tcp"
        // `dns_sd::resolve(...)` on this thread, `co_await dns_sd::async_resolve(...)` in a task
        SGCL_API expected<service, io::error> resolve(const string& name, const string& type, const mdns::options& o = {});

        SGCL_API async::task<expected<service, io::error>> async_resolve(const string& name, const string& type, const mdns::options& o = {}, async::stop_token stop = {}) noexcept;

        // The service types of the link (RFC 6763 §9, the PTRs of
        // _services._dns-sd._udp.local.), sorted, each once: those that
        // answered within the timeout
        // `dns_sd::types(...)` on this thread, `co_await dns_sd::async_types(...)` in a task
        SGCL_API expected<vector<string>, io::error> types(const mdns::options& o = {});

        SGCL_API async::task<expected<vector<string>, io::error>> async_types(const mdns::options& o = {}, async::stop_token stop = {}) noexcept;

        // A service published by a responder of its own (its host this
        // machine's name unless the service names one): probed for and
        // announced, about a second; close() of the responder withdraws it
        // `dns_sd::publish(...)` on this thread, `co_await dns_sd::async_publish(...)` in a task
        SGCL_API expected<mdns::responder, io::error> publish(const service& s, const mdns::options& o = {});

        SGCL_API async::task<expected<mdns::responder, io::error>> async_publish(const service& s, const mdns::options& o = {}) noexcept;

        // The one-line form: a service of a name, a type, a port and a TXT
        // record on every interface
        SGCL_INLINE_HOT expected<mdns::responder, io::error> publish(const string& name, const string& type, uint16_t port, const txt_record& txt = {}) {
            service s;
            s.name = name;
            s.type = type;
            s.port = port;
            s.txt = txt;
            return detail::dns_sd_publish(s, mdns::options()).wait();
        }
    }
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::net::dns_sd::txt_record) == 24);
    static_assert(alignof(sgcl::net::dns_sd::txt_record) == 8);
    static_assert(sizeof(sgcl::net::dns_sd::service) == 120);
    static_assert(alignof(sgcl::net::dns_sd::service) == 8);
    static_assert(sizeof(sgcl::net::dns_sd::event) == 40);
    static_assert(alignof(sgcl::net::dns_sd::event) == 8);
    static_assert(sizeof(sgcl::net::mdns::options) == 56);
    static_assert(alignof(sgcl::net::mdns::options) == 8);
    static_assert(sizeof(sgcl::net::mdns::responder) == 8);
    static_assert(alignof(sgcl::net::mdns::responder) == 8);
    static_assert(sizeof(sgcl::net::dns_sd::browser) == 8);
    static_assert(alignof(sgcl::net::dns_sd::browser) == 8);
}
#endif
// ABI layout end
