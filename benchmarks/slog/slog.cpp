//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The slog module: what a record costs, one case a run (benchmarks/go/slog
// has the Go side, the same records through log/slog). Prints one line of
// named fields: case=<name> impl=sgcl ns=<per record> allocs=<per record>
// (allocs: the program's operator new, plain memory; managed objects are
// tests/slog/heap.cpp's).
//
//   slog <case> [path]
//
//   text_info3          info with three attributes (a text, an int, a duration), text, to io::discard
//   text_disabled       a debug record under a logger at info
//   text_with5          a logger with five attributes of with(), info with one more
//   json_info3          text_info3 as JSON
//   json_described      JSON, a type described by three fields (Go: slog.Group of the same three)
//   text_buffered       text_info3 through options::buffered, to io::discard
//   text_file           text_info3 to a file opened for appending (path)
//   text_file_buffered  the same through options::buffered
//   syslog_unix         text_info3 through slog::syslog to a datagram socket at path that a thread drains
//                       (RFC 3164, the local format; Go: log/syslog.Dial("unixgram", path) under slog's text)
//   syslog_stream       text_info3 through slog::syslog to a remote stream (a writer that drops it, io::discard),
//                       RFC 5424 with octet counting (no Go side: log/syslog writes only to a connection it dials)
//   text_rotating       text_info3 to a rotating_file at path (16 MB a file, 3 kept: rotations within the run;
//                       Go: a rotating writer of lumberjack's shape written out, a mutex, a size, a rename)
//   reopenmany          rotating_file::reopen() from k threads at once (2 x the cores; argv[3]), n of them in all
//                       (argv[4], 20000), at path: ns per reopen, cpu= the process's (RULES 7, DESIGN 1122: the
//                       rotation's flag, which a reopen holds for its open and stat, under more threads than
//                       cores; no Go side: lumberjack's shape has no reopen)
//   parallel_text       text_info3 from 8 threads at once, to io::discard: ns per record of the whole
//   text_info5          info with five attributes (method, status, took, user, path), text, the default
//                       redaction (options::redact, DESIGN 625); Go: slog's text with a ReplaceAttr that
//                       redacts the same keys
//   text_info5_noredact the same, options::redact = {} (Go: no ReplaceAttr)
//   text_info5_hook     the same with a replace_attr that allows every attribute (no Go side)
//   json_info5, json_info5_noredact   the two as JSON
//   handler_info5_redact text_info5's record to a handler of the program (it does nothing), the default
//                       redaction, no hook, nothing redacted: the scan alone, no copy (Go: a handler that
//                       applies the same redaction to a new slog.Record before one that does nothing)
//   handler_info5_redact_token the same record with "token" in place of "path": the default redaction
//                       changes it, so the handler gets a copy (Go: the same handler)
//   handler_info5_hook  text_info5's record to a handler of the program (it does nothing), the default
//                       redaction and a replace_attr that allows every attribute: the scan of the record
//                       for the handler (no copy: nothing touched; Go: the handler above with the hook)
//   handler_info5_replace the same with a replace_attr that replaces "status": the scan and the copy the
//                       handler gets (Go: the same)
//   handler_clone5      text_info5's record, options::redact = {}, to a handler that keeps a clone() of each
//                       record until the next one, as a handler that queues them does (Go: Record.Clone)
//   handler_context     text_info3 to a handler of the program inside with_context's two attributes, the
//                       default redaction: the task's and the logger's attributes in one tree a record
//                       (Go: context_text's handler before the redacting one)
//   handler_direct      a record handed to a handler of the program's (it counts) by a direct call of its
//                       handle(): the floor of handler_value (no Go side)
//   handler_value       the same record through slog::handler, made of a tracked_ptr to that handler: one
//                       indirect call through the value's table (DESIGN 734: ~2 ns; no Go side)
//   handler_bind        slog::handler made of a slog::memory and dropped, per iteration: the binding of a
//                       handle's state, a tracked_ptr copy and nothing allocated (no Go side)
//   with_request        a logger's with("request_id", n) for each record, then info with one attribute,
//                       text, as a request handler does (Go: Logger.With)
//   text_map16          info with a described request whose field headers is a sorted_map<string, string>
//                       of 16 entries (one of them "authorization"), and two attributes more, text, the
//                       default redaction: a map's keys looked at (DESIGN 1005); Go: slog.Group("req",
//                       path, headers map) under a ReplaceAttr redacting the same keys (log/slog's
//                       ReplaceAttr does not reach a map's keys)
//   text_map16_noredact the same, options::redact = {} (Go: no ReplaceAttr)
//   handler_map16       text_map16's record to a handler of the program (it does nothing), the default
//                       redaction: the record reaches the handler as it is, the list in it for a read
//                       of a value (DESIGN 1005); Go: the handler of handler_info5_redact, whose
//                       ReplaceAttr does not reach a map's keys
//   handler_read_map16  the same to a handler that reads every value's text (a group's attributes one by
//                       one: the described request through as_group()), the default redaction: the map's
//                       keys looked at as the handler reads it (DESIGN 1005); Go: the same handler behind
//                       handler_info5_redact's ReplaceAttr, a.Value.String() of each, which does not reach
//                       a map's keys
//   handler_read_map16_noredact   the same, options::redact = {} (Go: no ReplaceAttr)
//   text_doc16          info with a json document of 16 members (one of them "authorization") as an
//                       attribute's own value, text, the default redaction: its compact text made when
//                       written, its member names looked at (DESIGN 1005); Go: json.Marshal of a
//                       map[string]any of the same members per record, as a string, under the
//                       ReplaceAttr of text_map16 (which does not look into it)
//   text_doc16_noredact the same, options::redact = {} (Go: no ReplaceAttr)
//   json_map16, json_map16_noredact   the two as JSON
//   text_hmap16         text_map16 with the headers in a map<string, string> (hashed), written in its keys'
//                       order by core's sorted_plain iteration (DESIGN 1550); Go: the same as text_map16
//   json_hmap16         the same as JSON, which writes a hashed map in its keys' order (json.Marshal's)
//   text_order10        info with a described order whose field items is a vector of ten described items (a
//                       text, two numbers), text, options::redact = {}: the walk by index over records, each
//                       noted while it is written (DESIGN 1522); Go: slog.Group("order", id, items []item)
//   json_order10        the same as JSON
//   text_itemmap10      the order's items in a sorted_map<string, item> under their names: values that may run
//                       the program's code, written in the map's order (DESIGN 1522); Go: map[string]item
//   json_itemmap10      the same as JSON
//   text_ordergetter    text_order10 through a view whose items getter returns a reference to the vector: the
//                       walk copies it once and writes the copy (DESIGN 1522); Go: the group of a method's slice
//   json_ordergetter    the same as JSON
//   text_itemgetter     info with a described line whose item is read by a getter returning a reference to a
//                       described item: the walk copies the record once and writes the copy (DESIGN 1522); Go:
//                       a method's struct
//   json_itemgetter     the same as JSON
//   handler_order_hook  text_order10's record to a handler of the program (it does nothing), the default
//                       redaction and a replace_attr that allows every attribute: a library's vector of described
//                       items of plain fields, which core's marks tell runs none of the program's code, so the
//                       record is scanned where it lies, no copy (DESIGN 1522, 1544); Go: the handler of
//                       handler_info5_hook, its hook called into groups
//   handler_group_hook  text_info5's record with status and user in slog::group("req"), to that handler, the
//                       default redaction and an allowing replace_attr: the scan alone, no copy (Go: the same)
//   handler_group_redact the same without the hook
//   handler_status_hook info with a described status (an int, an enum and a string, the enum and the string
//                       omit_empty) to that handler with the allowing hook: an enum's emptiness is its underlying
//                       value, no operator of the program (DESIGN 1650, #64), so the scan alone, no copy (before
//                       package 1660 the record was copied before the scan: DESIGN 1522, N5); Go: slog.Group of
//                       the three fields
//   handler_statuskeep_hook the same with the enum not omit_empty: the scan alone, no copy (the control)
//   text_heldlist16, text_heldlist1000   info with a described holder whose field items is a list of n values
//                       with a text of their own (to_text: the program's code an element), options::redact =
//                       {}: the walk of a list held by its nodes (DESIGN 1544); Go: slog.Group("h", "items",
//                       []tag) of a type with String() and MarshalJSON()
//   text_heldsorted16, text_heldsorted1000   the same values in a sorted_map<string, tag> (keys key-100000 on):
//                       a map held by its nodes, written in its keys' order; Go: map[string]tag
//   text_heldhashed16, text_heldhashed1000   the same in a map<string, tag> (hashed); Go: map[string]tag
//   json_held…          the six as JSON
//
// The loop runs for about two seconds after a quarter of a second thrown away.
#include <benchmarks/common.h>
#include <sgcl/core.h>
#include <sgcl/async.h>
#include <sgcl/encoding.h>
#include <sgcl/io.h>
#include <sgcl/slog.h>

#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <new>
#include <string>
#include <thread>
#include <vector>

namespace {
    std::atomic<uint64_t> news{0};
}

void* operator new(size_t n) {
    news.fetch_add(1, std::memory_order_relaxed);
    if (void* p = std::malloc(n ? n : 1)) {
        return p;
    }
    throw std::bad_alloc();
}

void operator delete(void* p) noexcept {
    std::free(p);
}

void operator delete(void* p, size_t) noexcept {
    std::free(p);
}

using namespace sgcl;

namespace {
    struct Req {
        int id = 42;
        string path = "/users/42";
        double score = 0.75;

        void describe(field_list& f) {
            f.add("id", id);
            f.add("path", path);
            f.add("score", score);
        }
    };

    // A request with its headers, for the map16 cases: the map is a container value inside a described type
    struct HeadersReq {
        string path = "/users/42";
        sorted_map<string, string> headers;

        void describe(field_list& f) {
            f.add("path", path);
            f.add("headers", headers);
        }
    };

    // The same request with its headers in a hashed map, for the hmap16 cases
    struct HeadersHashedReq {
        string path = "/users/42";
        map<string, string> headers;

        void describe(field_list& f) {
            f.add("path", path);
            f.add("headers", headers);
        }
    };

    // An order of described items, for the order10 and itemmap10 cases
    struct Item {
        string sku;
        int qty = 0;
        double price = 0;

        void describe(field_list& f) {
            f.add("sku", sku);
            f.add("qty", qty);
            f.add("price", price);
        }
    };
    struct Order {
        int id = 7;
        vector<Item> items;

        void describe(field_list& f) {
            f.add("id", id);
            f.add("items", items);
        }
    };
    struct Line {
        int id = 3;
        Item item;
    };

    // A status with an enum, for the handler_status cases: the enum
    // omit_empty or not
    enum class Kind : int32_t { none = 0, page = 1 };
    struct Status {
        int code = 200;
        Kind kind = Kind::page;
        string user = "ala";

        void describe(field_list& f) {
            f.add("code", code);
            f.add("kind", kind).omit_empty();
            f.add("user", user).omit_empty();
        }
    };
    struct StatusKeep {
        int code = 200;
        Kind kind = Kind::page;
        string user = "ala";

        void describe(field_list& f) {
            f.add("code", code);
            f.add("kind", kind);
            f.add("user", user).omit_empty();
        }
    };
    struct ItemMap {
        int id = 7;
        sorted_map<string, Item> items;

        void describe(field_list& f) {
            f.add("id", id);
            f.add("items", items);
        }
    };

    // A value with a text of its own, for the held cases: its to_text, the
    // program's code, runs an element
    struct Tag {
        int v = 0;

        string to_text() const {
            return string(v & 1 ? "odd" : "even");
        }
        static optional<Tag> from_text(const string& s) {
            return Tag{s == "odd" ? 1 : 0};
        }
    };
    template<class C>
    struct Tags {
        C items;

        void describe(field_list& f) {
            f.add("items", items);
        }
    };

    // n tags in C, a map's keys key-100000 on
    template<class C>
    Tags<C> tags_of(size_t n) {
        Tags<C> h;
        for (size_t i = 0; i < n; ++i) {
            if constexpr (requires { h.items.push_back(Tag{}); }) {
                h.items.push_back(Tag{int(i)});
            } else {
                h.items[string("key-" + std::to_string(100000 + i))] = Tag{int(i)};
            }
        }
        return h;
    }

    // A handler of the program that does nothing with a record
    struct Ignore {
        using families = sgcl::families<slog::family::handler>;   // DESIGN 783: a handler of the program's declares the family
        void handle(const slog::record&) const {}
    };

    // A handler of the program that reads every value's text, a group's
    // attributes one by one
    struct ReadText {
        using families = sgcl::families<slog::family::handler>;
        size_t* n;

        void handle(const slog::record& r) const {
            for (slog::attr a : r) {
                read(a);
            }
        }

        void read(const slog::attr& a) const {
            slog::value v = a.value();
            if (v.type() == slog::value::kind::group) {
                for (slog::attr c : v.as_group()) {
                    read(c);
                }
            } else {
                *n += v.text().size();
            }
        }
    };

    // A handler of the program that counts the records it is given
    struct Count {
        using families = sgcl::families<slog::family::handler>;
        uint64_t* n;

        void handle(const slog::record&) const {
            ++*n;
        }
    };

    // The direct call of handler_direct, out of line as a call through the
    // value's table is: the two cases differ by the indirection alone
    [[gnu::noinline]] void handle_direct(const Count& c, const slog::record& r) {
        c.handle(r);
    }

    // The last record a Clone kept: a managed object's, as a queue of the
    // program would hold it
    struct Keep {
        slog::record last;
    };

    // A handler of the program that keeps a clone() of each record until
    // the next one
    struct Clone {
        using families = sgcl::families<slog::family::handler>;   // DESIGN 783: a handler of the program's declares the family
        Keep* keep;

        void handle(const slog::record& r) const {
            keep->last = r.clone();
        }
    };

    // Records for about `seconds` after a warm-up: ns per record, allocs per record
    template<class F>
    void run(const char* name, F&& record, double seconds = 2.0) {
        auto t0 = bench::Clock::now();
        while (bench::seconds_since(t0) < 0.25) {
            for (int k = 0; k < 256; ++k) {
                record();
            }
        }
        uint64_t n = 0;
        uint64_t a0 = news.load();
        t0 = bench::Clock::now();
        double wall = 0;
        while (wall < seconds) {
            for (int k = 0; k < 1024; ++k) {
                record();
            }
            n += 1024;
            wall = bench::seconds_since(t0);
        }
        uint64_t a = news.load() - a0;
        std::printf("case=%s impl=sgcl ns=%.2f allocs=%.3f\n", name, wall * 1e9 / double(n), double(a) / double(n));
    }
}

int main(int argc, char** argv) {
    if (argc < 2) {
        std::fprintf(stderr, "usage: slog <case> [path]\n");
        return 2;
    }
    const std::string what = argv[1];
    bench::Deadline deadline(what);   // a case that waits for an event ends with a FAILED line past its deadline (DESIGN 808)
    const auto took = 1500 * microsecond;
    const string method = "GET";
    if (what == "text_map16" || what == "text_map16_noredact" || what == "json_map16" || what == "json_map16_noredact" || what == "handler_map16"
        || what == "handler_read_map16" || what == "handler_read_map16_noredact") {
        // a request's headers as one attribute: 16 entries, one a secret's key
        HeadersReq req;
        const char* names[16] = {"accept", "accept-encoding", "accept-language", "authorization", "cache-control", "connection", "content-length",
                                 "content-type", "host", "origin", "pragma", "referer", "sec-fetch-mode", "te", "user-agent", "x-request-id"};
        for (const char* n : names) {
            req.headers[string(n)] = string("value-of-the-header");
        }
        const bool json = what[0] == 'j';
        const bool redact = what.find("noredact") == std::string::npos;
        size_t read = 0;
        const bool reads = what.starts_with("handler_read");
        auto log = what == "handler_map16" ? slog::logger(slog::options{.handler = slog::handler(Ignore{})})
                   : reads && redact      ? slog::logger(slog::options{.handler = slog::handler(ReadText{&read})})
                   : reads                ? slog::logger(slog::options{.handler = slog::handler(ReadText{&read}), .redact = {}})
                   : redact               ? slog::logger(slog::options{.out = io::discard, .json = json})
                                          : slog::logger(slog::options{.out = io::discard, .json = json, .redact = {}});
        run(what.c_str(), [&] { log.info("request", "method", method, "req", req, "status", 200); });
        if (reads && read == 0) {
            std::fprintf(stderr, "%s: the handler read nothing\n", what.c_str());
            return 1;
        }
    } else if (what == "text_hmap16" || what == "json_hmap16") {
        HeadersHashedReq req;
        const char* names[16] = {"accept", "accept-encoding", "accept-language", "authorization", "cache-control", "connection", "content-length",
                                 "content-type", "host", "origin", "pragma", "referer", "sec-fetch-mode", "te", "user-agent", "x-request-id"};
        for (const char* n : names) {
            req.headers[string(n)] = string("value-of-the-header");
        }
        auto log = slog::logger(slog::options{.out = io::discard, .json = what[0] == 'j'});
        run(what.c_str(), [&] { log.info("request", "method", method, "req", req, "status", 200); });
    } else if (what == "text_ordergetter" || what == "json_ordergetter") {
        Order order;
        for (int k = 0; k < 10; ++k) {
            order.items.push_back(Item{string("sku-" + std::to_string(1000 + k)), k + 1, 2.5 * (k + 1)});
        }
        const mapper_view<Order> view({{"id", &Order::id}, {"items", [](const Order& o) -> const vector<Item>& { return o.items; }}});
        auto log = slog::logger(slog::options{.out = io::discard, .json = what[0] == 'j', .redact = {}});
        run(what.c_str(), [&] { log.info("order", "method", method, "order", slog::value(order, view)); });
    } else if (what == "text_itemgetter" || what == "json_itemgetter") {
        const Line line{3, Item{string("sku-1000"), 4, 12.5}};
        const mapper_view<Line> view({{"id", &Line::id}, {"item", [](const Line& l) -> const Item& { return l.item; }}});
        auto log = slog::logger(slog::options{.out = io::discard, .json = what[0] == 'j', .redact = {}});
        run(what.c_str(), [&] { log.info("line", "method", method, "line", slog::value(line, view)); });
    } else if (what == "handler_order_hook") {
        Order order;
        for (int k = 0; k < 10; ++k) {
            order.items.push_back(Item{string("sku-" + std::to_string(1000 + k)), k + 1, 2.5 * (k + 1)});
        }
        slog::options o{.handler = slog::handler(Ignore{})};
        o.replace_attr = [](const slog::attr_path&, const slog::attr&) { return decision<slog::attr>::allow(); };
        auto log = slog::logger(o);
        run(what.c_str(), [&] { log.info("order", "method", method, "order", order); });
    } else if (what == "handler_group_hook" || what == "handler_group_redact") {
        slog::options o{.handler = slog::handler(Ignore{})};
        if (what == "handler_group_hook") {
            o.replace_attr = [](const slog::attr_path&, const slog::attr&) { return decision<slog::attr>::allow(); };
        }
        auto log = slog::logger(o);
        const string user = "ala";
        const string path = "/api/v1/items";
        run(what.c_str(), [&] { log.info("request", "method", method, slog::group("req", "status", 200, "user", user), "took", took, "path", path); });
    } else if (what == "handler_status_hook" || what == "handler_statuskeep_hook") {
        slog::options o{.handler = slog::handler(Ignore{})};
        o.replace_attr = [](const slog::attr_path&, const slog::attr&) { return decision<slog::attr>::allow(); };
        auto log = slog::logger(o);
        const string path = "/api/v1/items";
        if (what == "handler_status_hook") {
            const Status st;
            run(what.c_str(), [&] { log.info("request", "method", method, "status", st, "took", took, "path", path); });
        } else {
            const StatusKeep st;
            run(what.c_str(), [&] { log.info("request", "method", method, "status", st, "took", took, "path", path); });
        }
    } else if (what == "text_order10" || what == "json_order10" || what == "text_itemmap10" || what == "json_itemmap10") {
        Order order;
        ItemMap by_name;
        for (int k = 0; k < 10; ++k) {
            Item it{string("sku-" + std::to_string(1000 + k)), k + 1, 2.5 * (k + 1)};
            order.items.push_back(it);
            by_name.items[it.sku] = it;
        }
        auto log = slog::logger(slog::options{.out = io::discard, .json = what[0] == 'j', .redact = {}});
        if (what.ends_with("order10")) {
            run(what.c_str(), [&] { log.info("order", "method", method, "order", order); });
        } else {
            run(what.c_str(), [&] { log.info("order", "method", method, "order", by_name); });
        }
    } else if (what.starts_with("text_held") || what.starts_with("json_held")) {
        const std::string form = what.substr(9);
        const size_t n = form.ends_with("1000") ? 1000 : form.ends_with("16") ? 16 : 0;
        const std::string kind = form.substr(0, form.size() - (n == 1000 ? 4 : 2));
        if (!n || (kind != "list" && kind != "sorted" && kind != "hashed")) {
            std::fprintf(stderr, "unknown case %s\n", what.c_str());
            return 1;
        }
        auto log = slog::logger(slog::options{.out = io::discard, .json = what[0] == 'j', .redact = {}});
        auto go = [&](const auto& h) {
            if (size_t(h.items.size()) != n) {
                std::fprintf(stderr, "%s: %zu elements\n", what.c_str(), size_t(h.items.size()));
                std::exit(1);
            }
            run(what.c_str(), [&] { log.info("m", "h", h); });
        };
        if (kind == "list") {
            go(tags_of<list<Tag>>(n));
        } else if (kind == "sorted") {
            go(tags_of<sorted_map<string, Tag>>(n));
        } else {
            go(tags_of<map<string, Tag>>(n));
        }
    } else if (what == "text_doc16" || what == "text_doc16_noredact") {
        const char* names[16] = {"accept", "accept-encoding", "accept-language", "authorization", "cache-control", "connection", "content-length",
                                 "content-type", "host", "origin", "pragma", "referer", "sec-fetch-mode", "te", "user-agent", "x-request-id"};
        std::string text = "{";
        for (const char* n : names) {
            text += std::string(text.size() > 1 ? "," : "") + "\"" + n + "\":\"value-of-the-header\"";
        }
        text += "}";
        const encoding::json doc = encoding::json::parse(text).value();
        if (doc.size() != 16) {
            std::fprintf(stderr, "%s: the document has %zu members\n", what.c_str(), size_t(doc.size()));
            return 1;
        }
        auto log = what == "text_doc16" ? slog::logger(slog::options{.out = io::discard}) : slog::logger(slog::options{.out = io::discard, .redact = {}});
        run(what.c_str(), [&] { log.info("request", "method", method, "doc", doc, "status", 200); });
    } else if (what == "text_info3") {
        auto log = slog::logger(io::discard);
        run("text_info3", [&] { log.info("request", "method", method, "status", 200, "took", took); });
    } else if (what == "text_info3_noredact" || what == "json_info3_noredact") {
        // text_info3 and json_info3 with options::redact = {}: the redaction's own cost against them
        auto log = slog::logger(slog::options{.out = io::discard, .json = what[0] == 'j', .redact = {}});
        run(what.c_str(), [&] { log.info("request", "method", method, "status", 200, "took", took); });
    } else if (what == "fanout_text_json") {
        auto log = slog::fanout({slog::logger(io::discard), slog::logger(slog::options{.out = io::discard, .json = true})});
        run("fanout_text_json", [&] { log.info("request", "method", method, "status", 200, "took", took); });
    } else if (what == "context_text") {
        // the records of a task with two attributes of its context (with_context)
        auto log = slog::logger(io::discard);
        auto body = [&]() -> async::task<> {
            co_await slog::with_context("request_id", 7, "trace_id", "4bf92f3577b34da6");
            run("context_text", [&] { log.info("request", "method", method, "status", 200, "took", took); });
        };
        async::spawn(body()).wait();
    } else if (what == "color_text") {
        // coloured text lines (FORCE_COLOR makes io::discard show colour), no Go side: none in its standard library
        ::setenv("FORCE_COLOR", "1", 1);
        auto log = slog::logger(slog::options{.out = io::discard, .color = true});
        run("color_text", [&] { log.info("request", "method", method, "status", 200, "took", took); });
    } else if (what == "text_info5" || what == "text_info5_noredact" || what == "text_info5_hook" || what == "json_info5" || what == "json_info5_noredact") {
        const bool json = what.rfind("json", 0) == 0;
        slog::options o{.out = io::discard, .json = json};
        if (what.find("noredact") != std::string::npos) {
            o.redact = {};
        }
        if (what == "text_info5_hook") {
            o.replace_attr = [](const slog::attr_path&, const slog::attr&) { return decision<slog::attr>::allow(); };
        }
        auto log = slog::logger(o);
        const string user = "ala";
        const string path = "/api/v1/items";
        run(what.c_str(), [&] { log.info("request", "method", method, "status", 200, "took", took, "user", user, "path", path); });
    } else if (what == "handler_info5_redact_token") {
        auto log = slog::logger(slog::options{.handler = slog::handler(Ignore{})});
        const string user = "ala";
        const string token = "eyJhbGciOiJIUzI1NiJ9";
        run(what.c_str(), [&] { log.info("request", "method", method, "status", 200, "took", took, "user", user, "token", token); });
    } else if (what == "handler_clone5") {
        Keep keep;
        auto log = slog::logger(slog::options{.handler = slog::handler(Clone{&keep}), .redact = {}});
        const string user = "ala";
        const string path = "/api/v1/items";
        run(what.c_str(), [&] { log.info("request", "method", method, "status", 200, "took", took, "user", user, "path", path); });
    } else if (what == "handler_context") {
        auto log = slog::logger(slog::options{.handler = slog::handler(Ignore{})});
        auto body = [&]() -> async::task<> {
            co_await slog::with_context("request_id", 7, "trace_id", "4bf92f3577b34da6");
            run("handler_context", [&] { log.info("request", "method", method, "status", 200, "took", took); });
        };
        async::spawn(body()).wait();
    } else if (what == "handler_direct" || what == "handler_value") {
        uint64_t n = 0;
        tracked_ptr<Count> c = make_tracked<Count>(Count{&n});
        const slog::handler h(c);
        const slog::record r;
        if (what == "handler_direct") {
            run("handler_direct", [&] { handle_direct(*c, r); });
        } else {
            run("handler_value", [&] { h.handle(r); });
        }
        if (n == 0) {
            return 1;
        }
    } else if (what == "handler_bind") {
        slog::memory kept;
        uint64_t held = 0;
        run("handler_bind", [&] {
            slog::handler h(kept);
            held += bool(h);
        });
        if (held == 0) {
            return 1;
        }
    } else if (what == "with_request") {
        auto log = slog::logger(io::discard);
        int64_t id = 0;
        run(what.c_str(), [&] { log.with("request_id", ++id).info("request", "status", 200); });
    } else if (what == "handler_info5_redact" || what == "handler_info5_hook" || what == "handler_info5_replace") {
        slog::options o{.handler = slog::handler(Ignore{})};
        if (what == "handler_info5_redact") {
            // the default redaction alone
        } else if (what == "handler_info5_hook") {
            o.replace_attr = [](const slog::attr_path&, const slog::attr&) { return decision<slog::attr>::allow(); };
        } else {
            o.replace_attr = [](const slog::attr_path&, const slog::attr& a) {
                if (a.key().size() == 6 && std::memcmp(a.key().data(), "status", 6) == 0) {
                    return decision<slog::attr>::replace(slog::attr(string("status"), 201));
                }
                return decision<slog::attr>::allow();
            };
        }
        auto log = slog::logger(o);
        const string user = "ala";
        const string path = "/api/v1/items";
        run(what.c_str(), [&] { log.info("request", "method", method, "status", 200, "took", took, "user", user, "path", path); });
    } else if (what == "text_disabled") {
        auto log = slog::logger(io::discard);
        run("text_disabled", [&] { log.debug("request", "method", method, "status", 200, "took", took); });
    } else if (what == "text_with5") {
        auto log = slog::logger(io::discard).with("service", "api", "node", "n1", "version", 3, "region", "eu-central", "tls", true);
        run("text_with5", [&] { log.info("request", "status", 200); });
    } else if (what == "json_info3") {
        auto log = slog::logger(slog::options{.out = io::discard, .json = true});
        run("json_info3", [&] { log.info("request", "method", method, "status", 200, "took", took); });
    } else if (what == "json_described") {
        auto log = slog::logger(slog::options{.out = io::discard, .json = true});
        const Req req;
        run("json_described", [&] { log.info("request", "req", req); });
    } else if (what == "text_buffered") {
        auto log = slog::logger(slog::options{.out = io::discard, .buffered = true});
        run("text_buffered", [&] { log.info("request", "method", method, "status", 200, "took", took); });
        log.flush();
    } else if (what == "text_file" || what == "text_file_buffered") {
        if (argc < 3) {
            std::fprintf(stderr, "a path for the file\n");
            return 2;
        }
        auto f = io::open(string(argv[2]), io::open_flags::write | io::open_flags::create | io::open_flags::append);
        if (!f) {
            std::fprintf(stderr, "%s\n", f.error().message().data());
            return 1;
        }
        auto log = slog::logger(slog::options{.out = *f, .buffered = (what == "text_file_buffered")});
        run(what.c_str(), [&] { log.info("request", "method", method, "status", 200, "took", took); }, 1.0);
        log.flush();
        (void)f->close();
    } else if (what == "syslog_unix") {
        if (argc < 3) {
            std::fprintf(stderr, "a path for the socket\n");
            return 2;
        }
        int fd = ::socket(AF_UNIX, SOCK_DGRAM, 0);
        sockaddr_un a{};
        a.sun_family = AF_UNIX;
        std::snprintf(a.sun_path, sizeof a.sun_path, "%s", argv[2]);
        ::unlink(argv[2]);
        if (::bind(fd, reinterpret_cast<sockaddr*>(&a), sizeof a) != 0) {
            std::perror("bind");
            return 1;
        }
        std::atomic<bool> stop{false};
        std::thread drain([&] {
            char buf[4096];
            timeval tv{0, 100000};
            ::setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
            while (!stop.load()) {
                (void)::recv(fd, buf, sizeof buf, 0);
            }
        });
        auto h = slog::detail::SyslogAccess::at(argv[2], {.app_name = "bench", .format = slog::syslog::format::rfc3164});
        if (!h) {
            std::fprintf(stderr, "%s\n", h.error().message().data());
            return 1;
        }
        auto log = slog::logger(*h);
        run("syslog_unix", [&] { log.info("request", "method", method, "status", 200, "took", took); }, 1.0);
        stop.store(true);
        drain.join();
        ::close(fd);
        ::unlink(argv[2]);
    } else if (what == "syslog_stream") {
        slog::syslog h(io::writer(io::discard), {.app_name = "bench", .hostname = "h", .octet_counting = true});
        auto log = slog::logger(h);
        run("syslog_stream", [&] { log.info("request", "method", method, "status", 200, "took", took); }, 1.0);
    } else if (what == "text_rotating") {
        if (argc < 3) {
            std::fprintf(stderr, "a path for the file\n");
            return 2;
        }
        auto f = slog::rotating_file::open(string(argv[2]), {.max_size = 16 << 20, .keep = 3});
        if (!f) {
            std::fprintf(stderr, "%s\n", f.error().message().data());
            return 1;
        }
        auto log = slog::logger(slog::options{.out = *f});
        run(what.c_str(), [&] { log.info("request", "method", method, "status", 200, "took", took); }, 1.0);
        (void)f->close();
    } else if (what == "reopenmany") {
        if (argc < 3) {
            std::fprintf(stderr, "a path for the file\n");
            return 2;
        }
        unsigned k = argc > 3 && std::atol(argv[3]) > 0 ? unsigned(std::atol(argv[3])) : 2 * std::max(1u, std::thread::hardware_concurrency());
        long n = argc > 4 && std::atol(argv[4]) > 0 ? std::atol(argv[4]) : 20'000;
        n -= n % k;
        auto f = slog::rotating_file::open(string(argv[2]), {.max_size = 0, .keep = 3});
        if (!f) {
            std::fprintf(stderr, "%s\n", f.error().message().data());
            return 1;
        }
        std::atomic<long> failed{0};
        auto t0 = bench::Clock::now();
        std::vector<std::thread> threads;
        for (unsigned t = 0; t < k; ++t) {
            threads.emplace_back([&f, &failed, n, k] {
                slog::rotating_file mine = *f;   // on this thread's stack
                long bad = 0;
                for (long i = 0; i < n / long(k); ++i) {
                    bad += !mine.reopen();
                }
                failed.fetch_add(bad);
            });
        }
        for (auto& t : threads) {
            t.join();
        }
        double wall = bench::seconds_since(t0);
        std::printf("case=reopenmany impl=sgcl threads=%u ns=%.2f wall=%.2fs cpu=%.2fs failed=%ld\n", k, wall * 1e9 / double(n), wall, bench::cpu_seconds(), failed.load());
        (void)f->close();
    } else if (what == "parallel_text") {
        auto log = slog::logger(io::discard);
        constexpr int Threads = 8;
        std::atomic<bool> stop{false};
        std::atomic<uint64_t> total{0};
        auto t0 = bench::Clock::now();
        std::vector<std::thread> threads;
        for (int t = 0; t < Threads; ++t) {
            threads.emplace_back([&log, &stop, &total] {
                uint64_t n = 0;
                while (!stop.load(std::memory_order_relaxed)) {
                    for (int k = 0; k < 256; ++k) {
                        log.info("request", "method", "GET", "status", 200, "took", 1500 * microsecond);
                    }
                    n += 256;
                }
                total.fetch_add(n);
            });
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(2000));
        stop.store(true);
        for (auto& t : threads) {
            t.join();
        }
        double wall = bench::seconds_since(t0);
        std::printf("case=parallel_text impl=sgcl ns=%.2f allocs=0\n", wall * 1e9 / double(total.load()));
    } else {
        std::fprintf(stderr, "no such case: %s\n", what.c_str());
        return 2;
    }
    return 0;
}
