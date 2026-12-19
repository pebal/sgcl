//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// net::webdav on any bytes. Requests to the server's handling over a tree in
// memory (io::memory_fs with the test tree's limits, which has no outside): the input cut at '\n' into
// lines of "METHOD path", headers ("Depth: 1", "Destination: ...",
// "Overwrite: F", "If: (<...>)", "Timeout: ...", "Lock-Token: ...",
// "Range: ...", "If-Range: ...", "Principal: ..." for the request's
// principal, "Client: ..." for whose share of the lock table it counts in)
// and a body up to a line of ".", request after request on the same tree.
// What must hold: a status of HTTP's range; the dead properties within
// their limit; no path held after a request; the lock table's indexes as
// its locks (DESIGN 1003: every lock found by its token and among those
// that cover its root, the clients' counts summing to the size, none past
// its deadline after an expiry, none past a client's share); a 207 body
// that reads as XML of a multistatus; a GET's streamed rest read and its handle closed; and the
// client's reader of a multistatus (the first byte's bit 0) gives
// resources whose paths start with "/". The readers run on the input's own
// bytes or copies the handler makes.
// Built with libFuzzer (tests/fuzz/run.sh tests/net/fuzz/webdav_fuzz.cpp) or
// replayed by the library's own driver (tests/fuzz/driver.cpp).
#include <sgcl/net/webdav.h>
#include <tests/net/sftp/tree_helpers.h>
#include <src/net/webdav/server_state.h>
#include <sgcl/io/file.h>

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace {
    using namespace sgcl;
    namespace wd = sgcl::net::webdav::detail;

    void check(bool ok) {
        if (!ok) {
            __builtin_trap();
        }
    }

    // How many inputs reached the lock table's deep paths: a table holding
    // locks of two clients when checked, and a lock refused at a client's
    // share (507); a run of 1000 inputs or more reaching neither fails
    struct Reach {
        size_t inputs = 0;
        size_t two_clients = 0;
        size_t refused = 0;
    };
    Reach reach;
    constexpr size_t ReachInputs = 1000;

    void report_reach() {
        std::fprintf(stderr, "webdav: %zu inputs; a lock table of two clients checked in %zu, a lock refused at a share in %zu\n", reach.inputs,
                     reach.two_clients, reach.refused);
        check(reach.inputs < ReachInputs || (reach.two_clients > 0 && reach.refused > 0));
    }

    // The lock table's indexes agree with its locks (DESIGN 1003); true when
    // it held the locks of two clients or more
    bool check_locks(wd::DavLockTable& t, size_t share) {
        std::vector<const wd::DavLock*> all;
        auto take = [&](const wd::DavLock& l) {
            all.push_back(&l);
            return true;
        };
        t.each_covering(std::string(), [&](const wd::DavLock& l) { return l.root.empty() ? take(l) : true; });
        t.each_inside(std::string(), take);
        check(all.size() == t.size());   // every lock under the root's index, once
        std::map<std::string, size_t> counts;
        for (const wd::DavLock* l : all) {
            check(t.find(l->token) == l);
            bool covered = false;
            t.each_covering(l->root, [&](const wd::DavLock& c) {
                covered |= &c == l;
                return true;
            });
            check(covered);
            ++counts[l->client];
        }
        size_t sum = 0;
        for (auto& [client, n] : counts) {
            check(t.held_by(client) == n && n <= share);
            sum += n;
        }
        check(sum == t.size());
        const bool two_clients = counts.size() >= 2;
        const int64_t now = wd::dav_now();
        t.expire(now);
        all.clear();
        t.each_covering(std::string(), [&](const wd::DavLock& l) { return l.root.empty() ? take(l) : true; });
        t.each_inside(std::string(), take);
        for (const wd::DavLock* l : all) {
            check(l->expires == 0 || l->expires >= now);
        }
        return two_clients;
    }
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    if (size < 1) {
        return 0;
    }
    static const bool reported = std::atexit(report_reach) == 0;
    (void)reported;
    std::string_view in(reinterpret_cast<const char*>(data + 1), size - 1);
    if (data[0] & 1) {
        auto r = wd::dav_read_multistatus(std::string(in), "/dav", "fuzz", "/");
        if (r) {
            for (auto& res : *r) {
                check(!res.path.empty() && res.path.as_string_view()[0] == '/');
            }
        }
        return 0;
    }
    wd::DavState state;
    state.fs = wd::sd::Tree(sftp_test::memory_tree(sftp_test::FuzzBudget));   // the files' bytes bounded whatever a request says
    wd::DavSettings cfg;
    cfg.prefix = "/dav";
    cfg.max_copy_entries = 64;
    cfg.max_copy_bytes = uint64_t(1) << 20;
    cfg.max_property_bytes = 4096;
    cfg.max_locks_per_client = 3;   // a share the input reaches
    ++reach.inputs;
    bool two_clients = false, refused = false;
    size_t at = 0;
    auto line = [&]() -> optional<std::string> {
        if (at >= in.size()) {
            return nullopt;
        }
        size_t nl = in.find('\n', at);
        std::string l(in.substr(at, nl == std::string_view::npos ? std::string_view::npos : nl - at));
        at = nl == std::string_view::npos ? in.size() : nl + 1;
        return l;
    };
    for (int k = 0; k < 16; ++k) {
        auto first = line();
        if (!first) {
            break;
        }
        size_t sp = first->find(' ');
        if (sp == std::string::npos) {
            continue;
        }
        wd::DavRequest q;
        q.method = first->substr(0, sp);
        q.path = first->substr(sp + 1);
        q.host = "127.0.0.1";
        while (auto h = line()) {
            if (h->empty()) {
                break;
            }
            size_t colon = h->find(": ");
            if (colon == std::string::npos) {
                continue;
            }
            std::string name = h->substr(0, colon), value = h->substr(colon + 2);
            if (name == "Depth") q.depth = value;
            else if (name == "Destination") q.destination = value;
            else if (name == "Overwrite") q.overwrite = value;
            else if (name == "If") q.if_h = value;
            else if (name == "Timeout") q.timeout = value;
            else if (name == "Lock-Token") q.lock_token = value;
            else if (name == "Range") q.range = value;
            else if (name == "If-Range") q.if_range = value;
            else if (name == "Principal") q.principal = value;
            else if (name == "Client") q.client = value;
        }
        while (auto b = line()) {
            if (*b == ".") {
                break;
            }
            q.body += *b;
            q.body += '\n';
        }
        auto o = wd::dav_handle(state, cfg, q);
        check(o.status >= 100 && o.status <= 599);
        check(state.dead_bytes <= cfg.max_property_bytes);
        check(state.busy.empty() && state.dead_held == 0);   // every hold let go at the request's end
        two_clients |= check_locks(state.locks, cfg.max_locks_per_client);
        refused |= q.method == "LOCK" && o.status == 507 && state.locks.held_by(q.client.empty() ? q.principal : q.client) >= cfg.max_locks_per_client;
        if (o.status == 207) {
            auto ms = wd::dav_read_multistatus(o.body, "/dav", "fuzz", q.path);
            check(bool(ms));
        }
        if (o.stream >= 0) {
            // a GET past its first block: the rest read as the server streams it
            check(o.stream_at < o.stream_end);
            auto block = wd::dav_read_block(state, o.stream, o.stream_at, size_t(o.stream_end - o.stream_at));
            check(block.size() <= o.stream_end - o.stream_at);
            wd::dav_close_stream(state, o);
        }
    }
    reach.two_clients += two_clients;
    reach.refused += refused;
    return 0;
}
