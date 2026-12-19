//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// net::imap::client on any bytes from a server. The first byte picks the
// mode: bit 0 clear, the rest is one response taken apart by the client's
// parser (its kind, status and code, then its data by the parser of its
// name, and the client's state updated as an untagged response updates it);
// bit 0 set, the rest is everything a server sends to a client that
// connects (greeting, capabilities, the answers to LOGIN, ENABLE, SELECT,
// UID FETCH of every item, UID SEARCH, LIST, STATUS, IDLE, UID STORE with
// UNCHANGEDSINCE and UID COPY) over a pipe in
// memory, the client's own commands read and dropped. What must hold:
//   - never a crash, never a wait past the input's end: every call returns,
//     a value or an error;
//   - an error is of the documented kinds (the imap category, io's closed
//     and end of stream, the system's for a pipe closed);
//   - a fetch's messages each have a UID of the set asked; a store's
//     MODIFIED and a copy's COPYUID name at most the UIDs asked.
// Built with libFuzzer (tests/fuzz/run.sh tests/net/imap/fuzz/imap_response_fuzz.cpp)
// or replayed by the library's own driver.
#include <sgcl/net/imap/imap.h>
#include <sgcl/net/net.h>
// the library's own states the test reads (DESIGN 571 point 2: src/, never installed)
#include <src/net/imap/client_state.h>

#include <algorithm>
#include <cstdint>
#include <string>
#include <string_view>

namespace {
    using namespace sgcl;
    namespace imap = sgcl::net::imap;
    namespace d = sgcl::net::imap::detail;

    void check(bool ok) {
        if (!ok) {
            __builtin_trap();
        }
    }

    bool documented(const io::error& e) {
        const auto& cat = e.code().category();
        return cat == imap::category() || e.code() == io::errc::closed || e.code() == io::errc::unexpected_eof || cat == std::system_category() ||
               cat == std::generic_category() || e.code() == net::errc::invalid_url;
    }

    void parse_one(std::string_view s) {
        d::Response r;
        if (!d::parse_response(s, r)) {
            return;
        }
        if (r.kind == d::Response::Kind::untagged && r.status == d::Status::none) {
            d::Lexer x(s.substr(r.data_at));
            x.set_lenient(true);
            std::string scratch;
            const std::string name = d::to_upper(r.name);
            imap::message m;
            imap::list_entry e;
            string n;
            imap::status st;
            vector<uint32_t> v;
            uint64_t ms;
            d::Esearch es;
            vector<imap::thread> t;
            imap::namespaces ns;
            imap::quota q;
            vector<pair<string, string>> id;
            bool earlier;
            imap::sequence_set set;
            if (name == "FETCH") {
                if (d::parse_fetch(x, m, scratch) && m.body_structure) {
                    check(m.body_structure->part.size() < s.size() + 2);
                }
            } else if (name == "LIST" || name == "LSUB") {
                d::parse_list(x, e, s.size() & 1, scratch);
            } else if (name == "STATUS") {
                d::parse_status(x, n, st, true, scratch);
            } else if (name == "SEARCH" || name == "SORT") {
                d::parse_numbers(x, v, ms);
            } else if (name == "ESEARCH") {
                d::parse_esearch(x, es, scratch);
            } else if (name == "THREAD") {
                d::parse_threads(x, t);
            } else if (name == "NAMESPACE") {
                d::parse_namespace(x, ns, scratch);
            } else if (name == "QUOTA") {
                d::parse_quota(x, q, scratch);
            } else if (name == "ID") {
                d::parse_id(x, id, scratch);
            } else if (name == "VANISHED") {
                d::parse_vanished(x, earlier, set);
            }
        } else if (!r.code.empty()) {
            // the bound a client passes (client.cpp: the UIDs its command
            // named, at most what the mailbox holds; one for an APPEND),
            // here as many as the response's bytes, not the parsers'
            // default of a million (4 MB from "1:1000000", a number a
            // client never asks: fuzz 2026-10-15, 246 bytes made 1.36 MB)
            const uint64_t most = s.size();
            // a COPYUID's sets kept as ranges (DESIGN 596): as many UIDs
            // each, at most the bound, counted on the ranges; written as
            // text they read back the same; refused, nothing kept
            imap::copy_result c;
            if (d::parse_copyuid(r.code_data, c, most)) {
                uint64_t n_from = 0, n_to = 0;
                check(d::count_numbers(c.source, n_from) && d::count_numbers(c.destination, n_to));
                check(n_from == n_to && n_from > 0 && n_from <= most);
                auto from = imap::sequence_set::parse(c.source.to_string());
                auto to = imap::sequence_set::parse(c.destination.to_string());
                check(from && *from == c.source && to && *to == c.destination);
            } else {
                check(c.source.empty() && c.destination.empty() && c.uid_validity == 0);
            }
            uint32_t validity;
            vector<uint32_t> uids;
            check(!d::parse_appenduid(r.code_data, validity, uids, most) || uids.size() <= most);
        }
        auto impl = make_tracked<d::ClientImpl>();
        impl->has_mailbox = true;
        d::take_untagged(*impl, s, r);
    }

    async::task<void> server_side(net::connection c, std::string out) noexcept {
        (void)co_await c.async_write(string(out));
        (void)c.close_write();
        // the client's commands drained to its end
        vector<byte> buf(4096);   // managed: an async read keeps its buffer (DESIGN 825)
        for (;;) {
            auto r = co_await c.async_read(buf.as_slice());
            if (!r || *r == 0) {
                break;
            }
        }
    }

    void session(std::string_view in) {
        auto [client_end, server_end] = net::connection::in_memory();
        client_end.set_deadline(clock::now() + std::chrono::seconds(5));
        auto srv = async::spawn(server_side(server_end, std::string(in)));
        imap::client::options o;
        o.security = imap::security::none;
        o.user = "alice";
        o.password = "secret";
        o.timeout = std::chrono::seconds(5);
        o.max_literal_bytes = 1 << 16;
        auto c = imap::client::connect(client_end, o);
        if (c) {
            auto s = c->select("INBOX");
            check(s || documented(s.error()));
            imap::fetch_options f;
            f.envelope = f.body_structure = f.size = f.internal_date = f.modseq = true;
            f.sections = {string(""), string("1.2")};
            auto m = c->fetch(imap::sequence_set(1, 5), f);
            check(m || documented(m.error()));
            if (m) {
                for (const auto& x : *m) {
                    check(x.uid >= 1 && x.uid <= 5);
                }
            }
            auto se = c->search(imap::criteria::unseen());
            check(se || documented(se.error()));
            auto l = c->list();
            check(l || documented(l.error()));
            auto st = c->status("INBOX");
            check(st || documented(st.error()));
            auto i = c->idle(std::chrono::milliseconds(1));
            check(i || documented(i.error()));
            // the answers that carry sets of UIDs (MODIFIED, COPYUID):
            // bounded by what was asked, counted before they are expanded
            auto sm = c->store(imap::sequence_set(1, 5), imap::store_mode::add, {string("\\Seen")}, 5);
            check(sm || documented(sm.error()));
            if (sm) {
                check(sm->size() <= 5);
                for (uint32_t u : *sm) {
                    check(u >= 1 && u <= 5);   // only UIDs the command named (fix-imap-m M3)
                }
            }
            // a COPYUID's sets kept as ranges (DESIGN 596), the pairs
            // counted on them: as many UIDs each, never more than the
            // command can have copied, and none expanded by the client
            auto pairs = [](const imap::copy_result& r) -> uint64_t {
                uint64_t from = 0, to = 0;
                if (r.source.empty() && r.destination.empty()) {
                    return 0;
                }
                check(d::count_numbers(r.source, from) && d::count_numbers(r.destination, to) && from == to && from > 0);
                return from;
            };
            auto cp = c->copy(imap::sequence_set(1, 5), string("Archive"));
            check(cp || documented(cp.error()));
            if (cp) {
                check(pairs(*cp) <= 5);
                // each source UID one the command named, none twice (fix-imap-m M1): at most five ranges, each
                // within 1:5, none overlapping another
                auto rs = cp->source.ranges();
                check(rs.size() <= 5);
                for (size_t i = 0; i < rs.size() && i < 5; ++i) {
                    const auto [a, b] = rs[i];
                    check(a >= 1 && b <= 5 && a <= b);
                    for (size_t j = 0; j < i; ++j) {
                        check(rs[j].second < a || rs[j].first > b);
                    }
                }
            }
            // "*" and "$": held to the mailbox (EXISTS as the copy found and
            // left it) and the UIDs that can exist; no budget of
            // max_literal_bytes, the sets being ranges of the line's bytes
            for (const imap::sequence_set& uids : {imap::sequence_set::all(), imap::sequence_set::saved()}) {
                const uint64_t before = c->mailbox().exists;
                auto all = c->copy(uids, string("Archive"));
                check(all || documented(all.error()));
                if (all) {
                    check(pairs(*all) <= std::max<uint64_t>(before, c->mailbox().exists));
                    check(all->source.ranges().size() + all->destination.ranges().size() <= in.size());
                }
            }
            (void)c->close();
        } else {
            check(documented(c.error()));
        }
        (void)client_end.close();
        srv.wait();
    }
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    if (size < 1) {
        return 0;
    }
    std::string_view in(reinterpret_cast<const char*>(data + 1), size - 1);
    if (data[0] & 1) {
        session(in);
    } else {
        parse_one(in);
    }
    return 0;
}
