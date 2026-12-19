//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// imap::server: a FETCH's items, which the command's frame holds across the
// writes of its answers (DESIGN 1429): counted plain memory while the client
// does not read (tests/net/held_plain.h); sessions let go of inside such a
// FETCH leave the sweep nothing (tests/net/dropped_plain.h)
#include <tests/types.h>
#include <tests/net/dropped_plain.h>
#include <tests/net/held_plain.h>
#include <src/core/detail/counted_memory.h>
#include <sgcl/net/imap.h>
#include <sgcl/net/net.h>

#include <chrono>
#include <cstddef>
#include <cstdio>
#include <string>
#include <thread>

using namespace sgcl;
using namespace std::chrono_literals;

namespace {
    struct ImapServer {
        net::imap::memory_backend mail;
        net::imap::server server;
        net::listener listener;
        async::task<expected<void, io::error>> serving;

        // user u (password p) with one message of 8 MB: its answer outgrows
        // what the sockets take while the client reads no more
        ImapServer() {
            mail.add_user(string("u"), "p");
            std::string text = "Subject: s\r\nA: a\r\n\r\n";
            for (size_t i = 0; i < 80000; ++i) {
                text += std::string(98, 'b') + "\r\n";
            }
            EXPECT_TRUE(mail.append("u", "INBOX", string(text)));
            server.backend = net::imap::backend(mail);
            server.max_connections = 0;
            server.max_connections_per_address = 0;
            listener = *net::tcp::listen("127.0.0.1:0");
            serving = async::spawn(server.async_serve(listener));
        }

        ~ImapServer() {
            server.close();
            (void)serving.wait();
        }
    };

    // The login, the SELECT and a FETCH of the message whole and of the
    // header fields `names` names (each "F" and five digits)
    std::string fetch_with_fields(size_t names) {
        std::string list;
        for (size_t i = 0; i < names; ++i) {
            char n[16];
            std::snprintf(n, sizeof n, "%sF%05zu", i ? " " : "", i);
            list += n;
        }
        return "a1 LOGIN u p\r\na2 SELECT INBOX\r\na3 FETCH 1 (BODY.PEEK[] BODY.PEEK[HEADER.FIELDS (" + list + ")])\r\n";
    }

    net::connection send_to(const ImapServer& s, const std::string& bytes) {
        auto c = net::tcp::connect(string("127.0.0.1:" + std::to_string(s.listener.local_endpoint().port())));
        EXPECT_TRUE(c);
        if (!c) {
            return net::connection();
        }
        EXPECT_TRUE(c->write(span<const byte>(reinterpret_cast<const byte*>(bytes.data()), bytes.size())));
        // the answers read up to 64 KiB into the FETCH's, the sign that the
        // session writes it; then the client reads no more. A command's
        // refusal (a tagged NO or BAD) is a failure at once
        c->set_read_deadline(sgcl::clock::now() + sgcl_test::held_net());   // a net, not a measure
        std::string got;
        std::byte b[16384];
        size_t at = std::string::npos;
        while (at == std::string::npos || got.size() < at + 65536) {
            auto r = c->read(b);
            if (!r || *r == 0) {
                ADD_FAILURE() << "the session ended before the FETCH's answer";
                break;
            }
            got.append(reinterpret_cast<const char*>(b), *r);
            if (at == std::string::npos) {
                for (const char* refused : {"a1 NO", "a1 BAD", "a2 NO", "a2 BAD", "a3 NO", "a3 BAD"}) {
                    if (const size_t r = got.find(refused); r != std::string::npos) {
                        ADD_FAILURE() << "refused: " << got.substr(r, 64);
                        return *c;
                    }
                }
                at = got.find("* 1 FETCH");
            }
        }
        c->set_read_deadline(sgcl::clock::time_point());
        return *c;
    }
}

// A FETCH naming 8 000 header fields (55 999 bytes of names, under the
// command line's 64 KiB) beside the message whole, its answer blocked on a
// client that read its first 64 KiB and reads no more, against one field.
// The items are counted: the section's list of names, 8 000 strings in one
// block (each name of 6 bytes inside its string), at least 8 000 times a
// string's size, and the item's name as the answer spells it, the names
// and their spaces, 55 999 bytes more. The rise, the count read whole
// (tests/net/held_plain.h), is at least their sum less the count's slack;
// 316 468 B a session in the run that set it. Over the code before (6578f7a08)
// they were std::vector and std::string the count does not see: the rise
// is about 0
TEST(ImapCountedServers, AFetchsItemsAreCounted) {
    ImapServer s;
    const std::string control = fetch_with_fields(1);
    const std::string input = fetch_with_fields(8000);
    const size_t k = 4;
    const double items = 8000.0 * double(sizeof(sgcl::detail::CountedString)) + 55999.0;
    const auto held = sgcl_test::held_plain("imap fetch items", k, 0, 65536, [&](bool in) { return send_to(s, in ? input : control); },
                                            [&] { return s.server.connections() == k; }, [&] { return s.server.connections(); });
    EXPECT_GE(held.counted, items - sgcl_test::count_slack);
}

// Sessions let go of inside such a FETCH, their clients gone: what they
// leave the sweep. The bound: 4 096 B a session of the heap's whole
// figure, at n and 4n. The loop cannot see the counted form: a session's
// end frees the items either way; it bounds what the sweep is left
TEST(ImapCountedServers, SessionsLetGoOfInAFetchLeaveNoPlainMemory) {
    ImapServer s;
    const std::string control = fetch_with_fields(1);
    const std::string input = fetch_with_fields(8000);
    for (size_t n : {size_t(4), size_t(16)}) {
        auto d = sgcl_test::dropped_plain("imap fetch items", n, [&](bool in) {
            auto c = send_to(s, in ? input : control);
            (void)c.close();
            const auto limit = std::chrono::steady_clock::now() + sgcl_test::held_net();   // a net
            while (s.server.connections() != 0) {
                if (std::chrono::steady_clock::now() >= limit) {
                    ADD_FAILURE() << "a session did not end within the net";
                    return;
                }
                std::this_thread::sleep_for(200us);
            }
        }, 2);
        EXPECT_LT(d.heap_per_connection(), 4096.0) << "n " << n << ": control " << d.control_heap << " B, input " << d.input_heap << " B";
    }
}
