//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): the state of the types of
// sgcl/net/mdns.h, which the programs see declared only (DESIGN 571
// point 2; tools/move_bodies.py, HIDDEN)
#include <sgcl/async/detail/scheduler_core.h>
#include <sgcl/core/detail/api.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/io/error.h>
#include <sgcl/net/error.h>
#include <sgcl/net/interface.h>
#include <src/net/detail/dns_message.h>

#include <sgcl/net/mdns.h>
#include <src/net/detail/mdns_engine.h>
#include <mutex>
#include <unistd.h>

#include <string>
#include <string_view>

namespace sgcl::inline v1::net {
    namespace detail {

        // A label as text: printable, at most 63 bytes, not empty
        SGCL_INLINE_HOT bool mdns_label_ok(std::string_view l) noexcept {
            return !l.empty() && l.size() <= DnsMaxLabel;
        }

        // "_http._tcp" and the domain: the type's name in wire form; false
        // for a type that is not two labels, the first "_" and a name
        // (RFC 6335's 1-15 characters), the second "_tcp" or "_udp"
        SGCL_API bool mdns_type_name(std::string_view type, std::string_view domain, DnsName& type_out, DnsName& domain_out) noexcept;

        // An instance's name: its label before the type
        inline bool mdns_instance_name(const string& name, const DnsName& type, DnsName& out) noexcept {
            return mdns_label_ok(name.as_string_view()) && mdns_name({name.as_string_view()}, type, out);
        }

        // This machine's name, its first label, as a host of .local:
        // gethostname's (in a simulated run the run's machine's name,
        // run_hostname.h), the characters a host name takes kept and the
        // rest made '-'
        SGCL_API std::string mdns_machine_label();

        SGCL_API MdnsSettings mdns_settings(const vector<network_interface>& interfaces, bool v4, bool v6);

        inline io::error mdns_error(int code, const char* op, const string& what) noexcept {
            return system_error(code, op, what);
        }
    }
}

namespace sgcl::inline v1::net {
    namespace detail {
        struct ResponderState {
            tracked_ptr<MdnsEngine> engine;
            tracked_ptr<MdnsEntry> host;
            std::mutex m;
            vector<tracked_ptr<MdnsEntry>> services;
            vector<dns_sd::service> published;   // as given, their names as they are kept up to date
            bool closed = false;

            // Dropped unclosed: no goodbye, the sockets closed. The engine
            // read through if_alive() (core README, The rules, 5): a running
            // one is held by its readers' and timer's waits, so a dying one
            // has nothing to stop (DESIGN 675)
            ~ResponderState() {
                if (closed) {
                    return;
                }
                if (auto e = engine.if_alive()) {
                    mdns_stop(*e);
                }
            }
        };
    }
}
namespace sgcl::inline v1::net {
    namespace detail {
        struct BrowserState {
            tracked_ptr<MdnsEngine> engine;
            tracked_ptr<MdnsInbox> inbox;
            DnsName browsed;
            std::mutex m;
            bool closed = false;

            void close() noexcept {
                {
                    std::lock_guard lock(m);
                    if (closed) {
                        return;
                    }
                    closed = true;
                }
                async::detail::QuietWakes quiet;   // noexcept: the engine's task woken quietly (DESIGN 1130)
                mdns_unsubscribe(*engine, inbox, true);
                mdns_release(engine);
            }

            // The engine and the inbox read without if_alive(): while this
            // browser is a user of it (closed false), the engine is in the
            // hub's static root (mdns_engine.h: the hub), and the inbox is
            // in its subscribers, so neither dies in this sweep (DESIGN 675)
            ~BrowserState() {
                if (engine && !closed) {
                    async::detail::QuietWakes quiet;   // a destructor's wake (rule 5 of async; DESIGN 1130)
                    closed = true;
                    mdns_unsubscribe(*engine, inbox, true);
                    mdns_release(engine);
                }
            }
        };
    }
}
