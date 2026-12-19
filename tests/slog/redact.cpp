//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// slog's redaction by key and options::replace_attr (DESIGN 625) at their
// boundaries: the default list (the OWASP Logging Cheat Sheet's keys), case,
// a group's attributes, a described type's fields, a view's entries, with()'s
// and with_context's; an empty list; the length a key may have; secret_bytes
// written as [REDACTED] everywhere a text is made of it; the hook's verdicts
// on a record's own fields and its attributes, the groups' path, a hook that
// throws, a replacement that redaction catches, a handler of the program
// (the record replaced, an untouched one not copied); the redacted copy of
// a document, its memory at n and 4n, and one 10 000 levels deep on a thread
// of 128 KB. Expected lines are
// slog's format (Go's TextHandler and JSONHandler) with the value replaced.
#include <tests/slog/common.h>
#include <sgcl/crypto/secret.h>
#include <sgcl/encoding/json.h>
#include <sgcl/io/stream.h>
#include <tests/common/linearity.h>
#include <tests/common/memory_meter.h>
#include <tests/common/small_stack.h>
#include <tests/slog/redact_probe.h>
#include <sgcl/slog/memory.h>

#include <atomic>
#include <cstdio>
#include <stdexcept>
#include <utility>
#include <string>
#include <vector>

using namespace sgcl;
using slog_test::text_of;

namespace {
    std::string after_msg(const std::string& line) {
        auto at = line.find(" msg=");
        auto end = line.find('\n', at);
        return at == std::string::npos ? line : line.substr(at + 5, end - at - 5);
    }

    struct Account {
        string user;
        string password;
        string api_key;

        void describe(field_list& f) {
            f.add("user", user);
            f.add("password", password);
            f.add("API_KEY", api_key);
        }
    };

    // A handler of the program: the records it gets, as text
    struct Seen {
        using families = sgcl::families<slog::family::handler>;   // DESIGN 783: a handler of the program's declares the family
        std::vector<std::string>* lines;

        void handle(const slog::record& r) const {
            std::string s(r.message().data(), r.message().size());
            for (slog::attr a : r) {
                s += " " + std::string(a.key().data(), a.key().size()) + "=" + a.value().text().str();
            }
            lines->push_back(s);
        }
    };
}

TEST(SlogRedact_Tests, TheDefaultList) {
    auto [text, js] = slog_test::both([](slog::logger lg) {
        lg.info("m", "token", "t0k3n", "Password", "pw", "API_KEY", "k", "user", "ala", "set-cookie", "c=1");
    });
    EXPECT_EQ(after_msg(text), "m token=[REDACTED] Password=[REDACTED] API_KEY=[REDACTED] user=ala set-cookie=[REDACTED]");
    EXPECT_NE(js.find("\"token\":\"[REDACTED]\",\"Password\":\"[REDACTED]\",\"API_KEY\":\"[REDACTED]\",\"user\":\"ala\""), std::string::npos) << js;
    EXPECT_EQ(js.find("t0k3n"), std::string::npos);
    const auto keys = slog::default_redact();
    EXPECT_EQ(keys.size(), 13u);
}

TEST(SlogRedact_Tests, AtAnyDepth) {
    Account acc{string("ala"), string("hunter2"), string("abc")};
    auto view = mapper_view<Account>({{"user", &Account::user}, {"secret", &Account::password}});
    auto [text, js] = slog_test::both([&](slog::logger lg) {
        lg.with("cookie", "c", "service", "api")
            .group("req")
            .info("m", slog::group("auth", "authorization", "Bearer x", "scheme", "basic"), "acct", acc, "shown", slog::value(acc, view));
    });
    EXPECT_EQ(after_msg(text),
              "m cookie=[REDACTED] service=api req.auth.authorization=[REDACTED] req.auth.scheme=basic req.acct.user=ala req.acct.password=[REDACTED] "
              "req.acct.API_KEY=[REDACTED] req.shown.user=ala req.shown.secret=[REDACTED]");
    EXPECT_EQ(js.find("hunter2"), std::string::npos) << js;
    EXPECT_EQ(js.find("Bearer"), std::string::npos) << js;
    EXPECT_NE(js.find("\"auth\":{\"authorization\":\"[REDACTED]\",\"scheme\":\"basic\"}"), std::string::npos) << js;
}

namespace {
    // A described type holding a container (the module review's probe)
    struct Request {
        string path;
        sorted_map<string, string> headers;

        void describe(field_list& f) {
            f.add("path", path);
            f.add("headers", headers);
        }
    };

    struct Hop {
        string via;
        map<string, string> env;

        void describe(field_list& f) {
            f.add("via", via);
            f.add("env", env);
        }
    };

    // Containers reach a record as fields of a described type (a container
    // is no value of a record's own)
    struct Bag {
        vector<map<string, string>> list;
        sorted_map<string, Hop> hops;
        sorted_map<string, sorted_map<string, string>> deep;

        void describe(field_list& f) {
            f.add("list", list);
            f.add("hops", hops);
            f.add("deep", deep);
        }
    };

    struct Docs {
        encoding::json body;
        encoding::json plain;

        void describe(field_list& f) {
            f.add("body", body);
            f.add("plain", plain);
        }
    };

    struct Env {
        map<string, string> env;

        void describe(field_list& f) {
            f.add("env", env);
        }
    };
}

// Inside a container value the look covers a map's keys (module review D4,
// DESIGN 1005): the value under a key on the list written as [REDACTED], in
// text (%+v) and in JSON. Before: map[Authorization:Bearer s3cr3t
// password:hunter2] and {"Authorization":"Bearer s3cr3t","password":"hunter2"}
TEST(SlogRedact_Tests, AMapsKeysInsideAContainerValue) {
    Request r{string("/login"), {}};
    r.headers[string("Authorization")] = string("Bearer s3cr3t");
    r.headers[string("password")] = string("hunter2");
    r.headers[string("Accept")] = string("*/*");
    auto [text, js] = slog_test::both([&](slog::logger lg) {
        lg.info("request", "req", r);
    });
    EXPECT_EQ(after_msg(text), "request req.path=/login req.headers=\"map[Accept:*/* Authorization:[REDACTED] password:[REDACTED]]\"") << text;
    EXPECT_NE(js.find("\"headers\":{\"Accept\":\"*/*\",\"Authorization\":\"[REDACTED]\",\"password\":\"[REDACTED]\"}"), std::string::npos) << js;
    for (const std::string& line : {text, js}) {
        EXPECT_EQ(line.find("hunter2"), std::string::npos) << line;
        EXPECT_EQ(line.find("s3cr3t"), std::string::npos) << line;
    }
    // without a list: written as it is
    io::buffer out;
    slog::logger(slog::options{.out = out, .redact = {}}).info("request", "req", r);
    EXPECT_NE(slog_test::text_of(out).find("password:hunter2"), std::string::npos);
}

// Nested: a map in a vector, a described type in a map, a map in it; a key
// on the list hides its whole value (a map under "secret" never read)
TEST(SlogRedact_Tests, NestedContainers) {
    Bag b;
    b.list.push_back(map<string, string>{{string("token"), string("t1")}, {string("name"), string("a")}});
    b.hops[string("h1")] = Hop{string("proxy"), map<string, string>{{string("API_KEY"), string("k1")}}};
    b.deep[string("secret")][string("inner")] = string("s1");
    b.deep[string("open")][string("cookie")] = string("c1");
    auto [text, js] = slog_test::both([&](slog::logger lg) {
        lg.info("m", "bag", b);
    });
    for (const std::string& line : {text, js}) {
        for (const char* secret : {"t1", "k1", "s1", "c1"}) {
            EXPECT_EQ(line.find(secret), std::string::npos) << secret << " in " << line;
        }
    }
    EXPECT_NE(text.find("bag.list=\"[map[name:a token:[REDACTED]]]\""), std::string::npos) << text;
    EXPECT_NE(text.find("bag.hops=\"map[h1:{via:proxy env:map[API_KEY:[REDACTED]]}]\""), std::string::npos) << text;
    EXPECT_NE(text.find("bag.deep=\"map[open:map[cookie:[REDACTED]] secret:[REDACTED]]\""), std::string::npos) << text;
    EXPECT_NE(js.find("\"deep\":{\"open\":{\"cookie\":\"[REDACTED]\"},\"secret\":\"[REDACTED]\"}"), std::string::npos) << js;
    EXPECT_NE(js.find("\"hops\":{\"h1\":{\"via\":\"proxy\",\"env\":{\"API_KEY\":\"[REDACTED]\"}}}"), std::string::npos) << js;
}

// A document's member names (a document as a described type's field, which
// the writers write as a document; one given as an attribute's own value:
// ADocumentAsTheValue): an object's member under a key on the list
// holds the mark, at any depth (an array's objects too), the rest of the
// document as it was; a document without one written unchanged
TEST(SlogRedact_Tests, ADocumentsMembers) {
    auto doc = encoding::json::parse(R"({"user":"ann","password":"hunter2","nested":{"list":[{"Token":"t0k"},{"x/y~z":1,"cookie":{"a":"c00"}}]},"a/b~c":{"secret":"s9x"}})").value();
    auto plain = encoding::json::parse(R"({"user":"bob","n":[1,2,{"k":"v"}]})").value();
    Docs d{doc, plain};
    auto [text, js] = slog_test::both([&](slog::logger lg) {
        lg.info("body", "d", d);
    });
    for (const std::string& line : {text, js}) {
        for (const char* secret : {"hunter2", "t0k", "c00", "s9x"}) {
            EXPECT_EQ(line.find(secret), std::string::npos) << secret << " in " << line;
        }
    }
    const std::string redacted =
        R"({"user":"ann","password":"[REDACTED]","nested":{"list":[{"Token":"[REDACTED]"},{"x/y~z":1,"cookie":"[REDACTED]"}]},"a/b~c":{"secret":"[REDACTED]"}})";
    EXPECT_NE(js.find("\"body\":" + redacted), std::string::npos) << js;
    EXPECT_NE(js.find(R"("plain":{"user":"bob","n":[1,2,{"k":"v"}]})"), std::string::npos) << js;
    EXPECT_NE(text.find("password"), std::string::npos) << text;   // the key stays, its value goes
    // the document itself is not changed by its redacted writing
    EXPECT_EQ(doc["password"].as_string(), string("hunter2"));
}

// The look over a document costs O(n) whatever its shape (DESIGN 1005): n
// members on the list at the bottom of a chain of n objects. A path built
// for each hit (n hits, each n levels deep) would make it n^2
TEST(SlogRedact_Tests, ADocumentsLookIsLinear) {
    auto gen = [](size_t n) {
        vector<encoding::json> leaves;
        for (size_t i = 0; i < n; ++i) {
            leaves.push_back(encoding::json::object({{string("password"), encoding::json("x")}}));
        }
        encoding::json doc = encoding::json::array(leaves);
        for (size_t i = 0; i < n; ++i) {
            doc = encoding::json::object({{string("a"), doc}});
        }
        return Docs{doc, encoding::json()};
    };
    slog::logger lg(slog::options{.out = io::discard, .json = true});
    EXPECT_LINEAR(gen, [&](const Docs& d) {
        lg.info("m", "d", d);
        return true;
    }, linearity::Options{.max_n = size_t(1) << 16});
}

namespace {
    // A chain of n one-member objects {"a":…} over {"password":"x"}: the
    // hit at the bottom, every level changed above it
    encoding::json doc_chain(size_t n) {
        encoding::json doc = encoding::json::object({{string("password"), encoding::json("x")}});
        for (size_t i = 0; i < n; ++i) {
            doc = encoding::json::object({{string("a"), doc}});
        }
        return doc;
    }

    // A flat object of n members "k0000000":1, the one in the middle named
    // "password": each member 13 bytes of text ("k0000000":1,)
    encoding::json doc_flat(size_t n) {
        std::string t = "{";
        char key[16];
        for (size_t i = 0; i < n; ++i) {
            std::snprintf(key, sizeof key, "k%07zu", i);
            t += (i ? ",\"" : "\"") + std::string(i == n / 2 ? "password" : key) + "\":1";
        }
        t += "}";
        return encoding::json::parse(string(t)).value();
    }

    // What the redaction adds to one write of a document with a member on
    // the list, per unit (DESIGN 1005, src/slog/detail/render.cpp
    // redacted_document), over the same write without a list, measured in
    // the same run (the control: the document's text, json::to_string's own
    // stack and text block, encoding's): the frames of its two walks on one
    // explicit stack (a SmallVector of ::operator new doubling, kept for the
    // second walk; a frame 48 bytes: three pointers, two counters, a base
    // and a flag), a frame's room for its children in `members` (reserved
    // once a frame, doubling across frames) and each changed object made
    // again (JsonAccess::object_of: its members' block, past 16 members the
    // index of bit_ceil(2n) 4-byte slots). The text of the copy is the
    // control's own length (the mark replaces one short value). Bounds a
    // quarter above the sum for the blocks' rounding to their size class
    // or pages (pitfall 21). The line itself is slog's buffer (malloc: not
    // counted, tests/common/memory_meter.h)
    constexpr double FrameBytes = 48;
    constexpr double MemberBytes = sizeof(encoding::json::member);   // 32: a string's word and a json's three
    constexpr double Rounding = 1.25;

    // The write measured at n and 4n, with the list and without (no copy)
    template<class Gen>
    void expect_redaction_linear(Gen gen, double peak_per_unit, double allocated_per_unit) {
        if (!memory_meter::managed_counted) {
            GTEST_SKIP() << "managed allocations are counted in Debug builds only (sgcl/core/detail/memory_counters.h)";
        }
        slog::logger lg(slog::options{.out = io::discard});
        slog::logger none(slog::options{.out = io::discard, .redact = {}});
        const memory_linearity::Result control = memory_linearity::measure(gen, [&](const encoding::json& doc) {
            none.info("m", "doc", doc);
            return true;
        }, memory_linearity::Options{.n = 4096, .peak_per_unit = 1, .allocated_per_unit = 1});
        ASSERT_FALSE(control.skipped) << control.reason;
        std::printf("the write without a list: %.1f B peak, %.1f B allocated a unit\n", control.peak_per_unit, control.allocated_per_unit);
        EXPECT_MEMORY_LINEAR(gen, [&](const encoding::json& doc) {
            lg.info("m", "doc", doc);
            return true;
        }, memory_linearity::Options{.n = 4096,
                                     .peak_per_unit = control.peak_per_unit + Rounding * peak_per_unit,
                                     .allocated_per_unit = control.allocated_per_unit + Rounding * allocated_per_unit});
    }
}

// The redacted copy of a chain costs O(n) memory (review D1 of package 1005;
// RULES 7 "Memory per unit"; options.md promises O(n)): one write of a chain
// n levels deep with the hit at the bottom, as the attribute's own value
// through the text writer, n (4096) against 4n. Per level over the control,
// from the code: the stack's frame, room for 2 at its last doubling and 1
// more while it moves (peak 3 frames, 4 allocated over all the doublings:
// 144 and 192 bytes); the level made again, a block of one member in a slot
// of at most twice it (64): peak 208, allocated 256 (the managed peak is its
// total). Measured in Debug: 200 B peak and 340 B allocated a level in all,
// the control 70 and 100
TEST(SlogRedact_Tests, ARedactedChainsMemoryIsLinear) {
    expect_redaction_linear([](size_t n) { return doc_chain(n); }, 3 * FrameBytes + 2 * MemberBytes, 4 * FrameBytes + 2 * MemberBytes);
}

// The same for a flat object of n members, one in the middle on the list:
// per member over the control, its room in `members` (32 bytes, the one
// frame's room reserved at once), the object made again (32) and its index
// slots (4 bytes each, bit_ceil(2n) of them: at most 16 a member): 80 bytes,
// peak and allocated alike (the walks' stack one frame deep). Measured in
// Debug: 117 B peak and 123 B allocated a member in all, the control 43
// and 48
TEST(SlogRedact_Tests, ARedactedFlatObjectsMemoryIsLinear) {
    expect_redaction_linear([](size_t n) { return doc_flat(n); }, 2 * MemberBytes + 16, 2 * MemberBytes + 16);
}

// with()'s container values are written once, redacted the same way
TEST(SlogRedact_Tests, AContainerInWith) {
    Env e{map<string, string>{{string("PASSWORD"), string("pw1")}, {string("HOME"), string("/h")}}};
    auto [text, js] = slog_test::both([&](slog::logger lg) {
        lg.with("ctx", e).info("m");
    });
    EXPECT_EQ(text.find("pw1"), std::string::npos) << text;
    EXPECT_EQ(js.find("pw1"), std::string::npos) << js;
    EXPECT_NE(js.find("\"PASSWORD\":\"[REDACTED]\""), std::string::npos) << js;
}

namespace {
    // A handler of the program that reads every value of a record as a
    // handler can (slog_test::read_all), during the call
    struct Reader {
        using families = sgcl::families<slog::family::handler>;
        std::vector<std::string>* reads;

        void handle(const slog::record& r) const {
            reads->push_back(slog_test::read_all(r));
        }
    };
}

// A handler reads a value with the logger's list (module review D4, DESIGN
// 1005): a key on the list inside a map, a described type's field in a
// container, a document's member as a field and as the attribute's own
// value, through text(), json(), as_string() and as_group(). Before: the
// four secrets read as they are (the writers redacted them, a handler not).
// With no list every secret is read: the reader reaches all four
TEST(SlogRedact_Tests, AProgramsHandlerReadsWithTheList) {
    std::vector<std::string> reads;
    const slog_test::Probe p = slog_test::probe();
    const encoding::json doc = slog_test::probe_document();
    slog::logger(slog::options{.handler = slog::handler(Reader{&reads})}).info("m", "p", p, "doc", doc);
    ASSERT_EQ(reads.size(), 1u);
    EXPECT_EQ(slog_test::probe_leaks(reads[0]), "") << reads[0];
    EXPECT_NE(reads[0].find(std::string("doc=") + slog_test::ProbeDocumentRedacted + " "), std::string::npos) << reads[0];
    EXPECT_NE(reads[0].find("map[Accept:*/* Authorization:[REDACTED]]"), std::string::npos) << reads[0];
    EXPECT_NE(reads[0].find("[{user:ann password:[REDACTED]}]"), std::string::npos) << reads[0];
    EXPECT_NE(reads[0].find(R"({"list":[{"Token":"[REDACTED]"}],"n":1})"), std::string::npos) << reads[0];
    reads.clear();
    slog::logger(slog::options{.handler = slog::handler(Reader{&reads}), .redact = {}}).info("m", "p", p, "doc", doc);
    ASSERT_EQ(reads.size(), 1u);
    EXPECT_EQ(slog_test::probe_leaks(reads[0]), "h3ad3r cr3d b0dy d0c") << reads[0];
    // the program's values are not changed by being read so
    EXPECT_EQ(doc["cookie"].as_string(), string("d0c"));
}

// The same values in with()'s attributes, a group of the call and a record
// a hook has touched (a copy made for the handler)
TEST(SlogRedact_Tests, AHandlerReadsWithAndGroupsAndACopy) {
    std::vector<std::string> reads;
    const slog_test::Probe p = slog_test::probe();
    const encoding::json doc = slog_test::probe_document();
    slog::logger lg(slog::options{.handler = slog::handler(Reader{&reads}), .replace_attr = [](const slog::attr_path&, const slog::attr& a) {
        return a.key() == "n" ? decision<slog::attr>::deny(string("no")) : decision<slog::attr>::allow();
    }});
    lg.with("w", p, "wdoc", doc).info("m", slog::group("g", "p", p, "doc", doc), "n", 1);
    ASSERT_EQ(reads.size(), 1u);
    EXPECT_EQ(slog_test::probe_leaks(reads[0]), "") << reads[0];
    EXPECT_EQ(reads[0].find("n=1"), std::string::npos) << reads[0];   // the hook's deny: the copy reached the handler
}

// The hook reads a value with the list, as a handler does (it is the
// program's code too)
TEST(SlogRedact_Tests, TheHookReadsWithTheList) {
    std::string seen;
    const slog_test::Probe p = slog_test::probe();
    const encoding::json doc = slog_test::probe_document();
    io::buffer out;
    slog::logger(slog::options{.out = out, .replace_attr = [&](const slog::attr_path&, const slog::attr& a) {
        slog_test::read_all(a, seen);
        return decision<slog::attr>::allow();
    }}).info("m", "p", p, "doc", doc);
    EXPECT_FALSE(seen.empty());
    EXPECT_EQ(slog_test::probe_leaks(seen), "") << seen;
    EXPECT_EQ(slog_test::probe_leaks(text_of(out)), "") << text_of(out);
    // an attribute the hook makes of the record's own value (a key renamed:
    // the map under p's field headers, the hook seeing a group's attributes
    // one by one; a group of them) is copied with the list too: to a writer
    // and to a handler. Before: the map's and the document's secrets in both
    auto rename = [](const slog::attr_path&, const slog::attr& a) {
        if (a.key() == "headers") {
            return decision<slog::attr>::replace(slog::attr("renamed", a.value()));
        }
        if (a.key() == "doc") {
            return decision<slog::attr>::replace(slog::attr("g", slog::group("", "d", a.value())));
        }
        return decision<slog::attr>::allow();
    };
    out.clear();
    slog::logger(slog::options{.out = out, .replace_attr = rename}).info("m", "p", p, "doc", doc);
    EXPECT_NE(text_of(out).find("renamed"), std::string::npos) << text_of(out);
    EXPECT_EQ(slog_test::probe_leaks(text_of(out)), "") << text_of(out);
    std::vector<std::string> reads;
    slog::logger(slog::options{.handler = slog::handler(Reader{&reads}), .replace_attr = rename}).info("m", "p", p, "doc", doc);
    ASSERT_EQ(reads.size(), 1u);
    EXPECT_NE(reads[0].find("renamed"), std::string::npos) << reads[0];
    EXPECT_EQ(slog_test::probe_leaks(reads[0]), "") << reads[0];
}

// A hook answering replace(a) with the attribute it was given: the copy a
// handler gets holds it, a described type's field too (whose attribute lives
// only while the record is walked), copied with the list. Before: the copy
// kept the address of the walk's attribute, read after the walk had left it
// (undefined: on 15f598236 a segmentation fault)
TEST(SlogRedact_Tests, AHookGivesBackItsAttribute) {
    std::vector<std::string> reads;
    const slog_test::Probe p = slog_test::probe();
    const encoding::json doc = slog_test::probe_document();
    slog::logger(slog::options{.handler = slog::handler(Reader{&reads}), .replace_attr = [](const slog::attr_path&, const slog::attr& a) {
        return a.key() == "doc" || a.key() == "headers" || a.key() == "n" ? decision<slog::attr>::replace(a) : decision<slog::attr>::allow();
    }}).info("m", "p", p, "doc", doc, "n", 7);
    ASSERT_EQ(reads.size(), 1u);
    EXPECT_EQ(slog_test::probe_leaks(reads[0]), "") << reads[0];
    EXPECT_NE(reads[0].find("headers=map[Accept:*/* Authorization:[REDACTED]] "), std::string::npos) << reads[0];
    EXPECT_NE(reads[0].find("\nn=7 7\n"), std::string::npos) << reads[0];
}

// slog::memory keeps a clone of each record, made with the look done: what
// it keeps holds none of the secrets (nor the list: the clone is read after
// the logger is gone)
TEST(SlogRedact_Tests, MemoryKeepsTheRecordsRedacted) {
    slog::memory mem;
    {
        const slog_test::Probe p = slog_test::probe();
        const encoding::json doc = slog_test::probe_document();
        slog::logger(slog::options{.handler = mem}).info("m", "p", p, "doc", doc);
    }
    collector::force_collect(true);
    auto records = mem.records();
    ASSERT_EQ(records.size(), 1u);
    const std::string read = slog_test::read_all(records[0]);
    EXPECT_EQ(slog_test::probe_leaks(read), "") << read;
    EXPECT_NE(read.find(std::string("doc=") + slog_test::ProbeDocumentRedacted + " "), std::string::npos) << read;
}

// A document given as an attribute's own value is written as before (its
// compact text; a JSON string in JSON), its members looked at by the list
// in the text and JSON writers too (DESIGN 1005); without a list, the text
// as it is
TEST(SlogRedact_Tests, ADocumentAsTheValue) {
    const encoding::json doc = slog_test::probe_document();
    auto [text, js] = slog_test::both([&](slog::logger lg) {
        lg.info("m", "doc", doc);
    });
    EXPECT_EQ(after_msg(text), R"(m doc="{\"user\":\"ann\",\"cookie\":\"[REDACTED]\"}")") << text;
    EXPECT_NE(js.find(R"("doc":"{\"user\":\"ann\",\"cookie\":\"[REDACTED]\"}")"), std::string::npos) << js;
    io::buffer out;
    slog::logger(slog::options{.out = out, .redact = {}}).info("m", "doc", doc);
    EXPECT_EQ(after_msg(text_of(out)), R"(m doc="{\"user\":\"ann\",\"cookie\":\"d0c\"}")");
    // a document that is no object or array is its text, looked at by nothing
    out.clear();
    slog::logger(slog::options{.out = out}).info("m", "doc", encoding::json(string("password")), "n", encoding::json(1.5));
    EXPECT_EQ(after_msg(text_of(out)), R"(m doc="\"password\"" n=1.5)");
}

TEST(SlogRedact_Tests, AnEmptyListAndOwnKeys) {
    io::buffer out;
    slog::logger(slog::options{.out = out, .redact = {}}).info("m", "token", "t");
    EXPECT_EQ(after_msg(text_of(out)), "m token=t");
    out.clear();
    slog::logger(slog::options{.out = out, .redact = {string("Ssn"), string("")}}).info("m", "ssn", "1", "token", "t");
    EXPECT_EQ(after_msg(text_of(out)), "m ssn=[REDACTED] token=t");
    // keys of any length and number: 64 and 65 bytes (the filter's words
    // are by length mod 64: 1 and 65 share one), a key one byte longer or
    // shorter than one held is no one
    const std::string k64(64, 'k');
    const std::string k65(65, 'k');
    out.clear();
    slog::logger(slog::options{.out = out, .redact = {string(k64), string(k65), string("k")}})
        .info("m", k64.c_str(), "v", k65.c_str(), "u", (k65 + "k").c_str(), "w", "K", 1, "kk", 2);
    EXPECT_EQ(after_msg(text_of(out)), "m " + k64 + "=[REDACTED] " + k65 + "=[REDACTED] " + k65 + "k=w K=[REDACTED] kk=2");
    static_assert(noexcept(slog::logger(std::declval<const slog::options&>())));
    vector<string> many;
    for (int i = 0; i < 1000; ++i) {
        many.push_back(string("key" + std::to_string(i)));
    }
    out.clear();
    slog::logger(slog::options{.out = out, .redact = many}).info("m", "key999", 1, "key1000", 2, "KEY0", 3);
    EXPECT_EQ(after_msg(text_of(out)), "m key999=[REDACTED] key1000=2 KEY0=[REDACTED]");
}

namespace {
    struct Token {
        string value;
        int64_t ttl = 0;

        void describe(field_list& f) {
            f.add("value", value);
            f.add("ttl", ttl);
        }
    };
}

// A group, a described type or a view under a key on the list is written
// whole as [REDACTED]: slog::group, a described type, with(), a view, in
// text, JSON and a handler of the program (review c1-g1 C3: only the leaves
// were checked, "token" = Token{...} wrote token.value=s3cr3t-bearer)
TEST(SlogRedact_Tests, AGroupUnderASecretsKey) {
    Token tok{string("s3cr3t-bearer"), 60};
    auto view = mapper_view<Token>({{"value", &Token::value}});
    auto [text, js] = slog_test::both([&](slog::logger lg) {
        lg.with("authorization", tok)
            .info("m", "token", tok, slog::group("password", "value", "hunter2"), "secret", slog::value(tok, view), slog::group("shown", "ttl", 1));
    });
    EXPECT_EQ(after_msg(text), "m authorization=[REDACTED] token=[REDACTED] password=[REDACTED] secret=[REDACTED] shown.ttl=1");
    EXPECT_EQ(js.find("s3cr3t"), std::string::npos) << js;
    EXPECT_EQ(js.find("hunter2"), std::string::npos) << js;
    EXPECT_NE(js.find("\"authorization\":\"[REDACTED]\",\"token\":\"[REDACTED]\",\"password\":\"[REDACTED]\",\"secret\":\"[REDACTED]\""), std::string::npos)
        << js;
    // deeper: a group's group
    io::buffer out;
    slog::logger(out).info("m", slog::group("req", slog::group("cookie", "sid", "abc"), "id", 7));
    EXPECT_EQ(after_msg(text_of(out)), "m req.cookie=[REDACTED] req.id=7");
    // a handler of the program gets the record with the group replaced
    std::vector<std::string> lines;
    slog::logger(slog::options{.handler = slog::handler(Seen{&lines})}).info("h", "token", tok, "n", 1);
    ASSERT_EQ(lines.size(), 1u);
    EXPECT_EQ(lines[0], "h token=[REDACTED] n=1");
}

// The hook comes after redaction: it sees [REDACTED] for a key on the list,
// never the value, so renaming the attribute cannot show it (review c1-g1
// M1: replace(attr("pw", a.value().text())) wrote pw=hunter2)
TEST(SlogReplaceAttr_Tests, TheHookNeverSeesARedactedValue) {
    Token tok{string("s3cr3t-bearer"), 60};
    std::vector<std::string> seen;
    auto hook = [&seen](const slog::attr_path&, const slog::attr& a) {
        const std::string k(a.key().data(), a.key().size());
        if (k == "password" || k == "token") {
            seen.push_back(k + "=" + a.value().text().str());
            return decision<slog::attr>::replace(slog::attr(string("pw"), a.value().text()));
        }
        return decision<slog::attr>::allow();
    };
    for (bool json : {false, true}) {
        io::buffer out;
        seen.clear();
        slog::logger(slog::options{.out = out, .json = json, .replace_attr = hook}).info("m", "password", "hunter2", "token", tok);
        const std::string line = text_of(out);
        EXPECT_EQ(line.find("hunter2"), std::string::npos) << line;
        EXPECT_EQ(line.find("s3cr3t"), std::string::npos) << line;
        EXPECT_EQ(seen, (std::vector<std::string>{"password=[REDACTED]", "token=[REDACTED]"}));
        EXPECT_NE(line.find(json ? "\"pw\":\"[REDACTED]\"" : "pw=[REDACTED]"), std::string::npos) << line;
    }
    // a handler of the program: the same
    std::vector<std::string> lines;
    seen.clear();
    slog::logger(slog::options{.handler = slog::handler(Seen{&lines}), .replace_attr = hook}).info("h", "password", "hunter2", "token", tok);
    ASSERT_EQ(lines.size(), 1u);
    EXPECT_EQ(lines[0], "h pw=[REDACTED] pw=[REDACTED]");
    EXPECT_EQ(seen, (std::vector<std::string>{"password=[REDACTED]", "token=[REDACTED]"}));
}

TEST(SlogRedact_Tests, ATasksAttributes) {
    io::buffer plain_out, out;
    auto plain = slog::logger(slog::options{.out = plain_out, .redact = {}});
    auto lg = slog::logger(out);
    async::spawn([](slog::logger a, slog::logger b) -> async::task<> {
        co_await slog::with_context("token", "t", "id", 7);
        a.info("m");
        b.info("m");
    }(plain, lg)).wait();
    EXPECT_EQ(after_msg(text_of(plain_out)), "m token=t id=7");          // the logger's list (none): written again
    EXPECT_EQ(after_msg(text_of(out)), "m token=[REDACTED] id=7");       // the default list, once
}

TEST(SlogRedact_Tests, SecretBytesAreRedactedEverywhere) {
    crypto::secret_bytes s(4);
    crypto::secret<4> fixed = crypto::detail::SecretAccess::make<4>();
    io::buffer out;
    slog::logger(slog::options{.out = out, .redact = {}}).info("m", "key", s, "fixed", fixed);
    EXPECT_EQ(after_msg(text_of(out)), "m key=[REDACTED] fixed=[REDACTED]");
    out.clear();
    slog::logger(slog::options{.out = out, .json = true, .redact = {}}).info("m", "key", s);
    EXPECT_NE(text_of(out).find("\"key\":\"[REDACTED]\""), std::string::npos);
    EXPECT_EQ(txt::format("{}", s).str(), "[REDACTED]");
    EXPECT_EQ(txt::format("<{}>", fixed).str(), "<[REDACTED]>");
}

TEST(SlogReplaceAttr_Tests, Verdicts) {
    io::buffer out;
    auto lg = slog::logger(slog::options{
        .out = out,
        .replace_attr = [](const slog::attr_path& g, const slog::attr& a) {
            const std::string k(a.key().data(), a.key().size());
            if (k == slog::time_key || k == "drop") {
                return decision<slog::attr>::deny(string("no"));
            }
            if (k == "rename") {
                return decision<slog::attr>::replace(slog::attr(string("renamed"), a.value().as_int()));
            }
            if (k == "n") {
                return decision<slog::attr>::replace(slog::attr(string("n"), a.value().as_int() * 2));
            }
            if (k == "as_group") {
                return decision<slog::attr>::replace(slog::attr(string("g"), slog::group("", "x", 1, "y", "z")));
            }
            if (k == "leak") {
                return decision<slog::attr>::replace(slog::attr(string("password"), string("in the clear")));   // redacted again
            }
            if (k == "where") {
                std::string p;
                for (size_t i = 0; i < g.size(); ++i) {
                    p += std::string(g[i].data(), g[i].size()) + "/";
                }
                return decision<slog::attr>::replace(slog::attr(string("where"), string(p)));
            }
            return decision<slog::attr>::allow();
        }});
    lg.group("outer").info("m", "drop", 1, "rename", 5, "n", 21, "as_group", 0, "leak", "x", slog::group("inner", "where", 0), "kept", true);
    EXPECT_EQ(text_of(out), "level=INFO msg=m outer.renamed=5 outer.n=42 outer.g.x=1 outer.g.y=z outer.password=[REDACTED] outer.inner.where=outer/inner/ outer.kept=true\n");
    // JSON: the record's own fields too
    out.clear();
    auto js = slog::logger(slog::options{.out = out, .json = true, .replace_attr = [](const slog::attr_path&, const slog::attr& a) {
        const std::string k(a.key().data(), a.key().size());
        if (k == slog::time_key) {
            return decision<slog::attr>::deny(string());
        }
        if (k == slog::level_key) {
            return decision<slog::attr>::replace(slog::attr(string("severity"), string("info!")));
        }
        return decision<slog::attr>::allow();
    }});
    js.with("svc", "a").info("hello", "k", 1);
    EXPECT_EQ(text_of(out), "{\"severity\":\"info!\",\"msg\":\"hello\",\"svc\":\"a\",\"k\":1}\n");
    // everything dropped: an empty object, an empty line
    out.clear();
    auto none = slog::logger(slog::options{.out = out, .json = true, .replace_attr = [](const slog::attr_path&, const slog::attr&) {
        return decision<slog::attr>::deny(string());
    }});
    none.info("m", "a", 1);
    EXPECT_EQ(text_of(out), "{}\n");
}

TEST(SlogReplaceAttr_Tests, AHookThatThrows) {
    io::buffer out;
    auto lg = slog::logger(slog::options{.out = out, .replace_attr = [](const slog::attr_path&, const slog::attr& a) -> decision<slog::attr> {
        if (std::string(a.key().data(), a.key().size()) == "bad") {
            throw std::runtime_error("hook failed");
        }
        return a.key().size() == 4 ? decision<slog::attr>::deny(string()) : decision<slog::attr>::allow();   // the time dropped: a line to compare
    }});
    EXPECT_NO_THROW(lg.info("m", "bad", 1, "ok", 2));
    EXPECT_EQ(text_of(out), "level=INFO msg=m bad=1 !replace_attr=\"hook failed\" ok=2\n");
}

TEST(SlogReplaceAttr_Tests, AHandlerOfTheProgram) {
    std::vector<std::string> lines;
    auto lg = slog::logger(slog::options{.handler = slog::handler(Seen{&lines}), .replace_attr = [](const slog::attr_path&, const slog::attr& a) {
        if (std::string(a.key().data(), a.key().size()) == "drop") {
            return decision<slog::attr>::deny(string());
        }
        return decision<slog::attr>::allow();
    }});
    const uint64_t c0 = slog::detail::rules_copies.load();
    lg.info("plain", "a", 1);
    EXPECT_EQ(slog::detail::rules_copies.load(), c0);   // nothing redacted or touched: the record as it is
    lg.with("token", "t").info("touched", "drop", 2, "b", 3);
    EXPECT_EQ(slog::detail::rules_copies.load(), c0 + 1);
    ASSERT_EQ(lines.size(), 2u);
    EXPECT_EQ(lines[0], "plain a=1");
    EXPECT_EQ(lines[1], "touched token=[REDACTED] b=3");
}

// The hook's replacement of one attribute is kept (HookOutcome::keep) until
// the copy for a handler of the program is made: a collection while the
// hook runs for a later attribute must not free it. The outcomes were kept
// in a std::vector, where the collector does not see the tracked word
// (lint_handles: container), so the second call's collection freed the
// first replacement and the copy read freed memory (fix-g1-handles).
TEST(SlogReplaceAttr_Tests, AReplacementOutlivesACollection) {
    const std::string kept(3000, 'k');   // a text in an arena block of its own
    std::vector<std::string> lines;
    auto lg = slog::logger(slog::options{.handler = slog::handler(Seen{&lines}), .replace_attr = [&](const slog::attr_path&, const slog::attr& a) {
        const std::string k(a.key().data(), a.key().size());
        if (k == "first") {
            return decision<slog::attr>::replace(slog::attr(string("first"), string(kept)));
        }
        if (k == "second") {
            // the first replacement held only by what the scan keeps
            collector::force_collect(true);
            collector::force_collect(true);
            // what a freed block would be given to next
            std::vector<std::string> reuse;
            for (int i = 0; i < 256; ++i) {
                reuse.emplace_back(kept.size(), 'X');
            }
        }
        return decision<slog::attr>::allow();
    }});
    lg.info("m", "before", 0, "first", 1, "second", 2);   // the replacement the second leaf's
    ASSERT_EQ(lines.size(), 1u);
    EXPECT_EQ(lines[0], "m before=0 first=" + kept + " second=2");
}

// A chain 10 000 levels deep with the hit at the bottom on a thread of 128 KB
// (RULES 5 "Small stack", 12.3; DESIGN 1005): the redaction's two walks
// keep their frames on the heap, so the text writer, the JSON writer and a
// handler reading the value (text(), json(), as_string()) write it with the
// secret's value replaced, as the attribute's own value and as a described
// type's field. A walk that recursed per level would overflow the stack
TEST(SlogRedact_Tests, ADeepDocumentOnASmallStack) {
    constexpr size_t Depth = 10000;
    encoding::json doc = encoding::json::object({{string("password"), encoding::json("s3cr3tdeep")}});
    for (size_t i = 0; i < Depth; ++i) {
        doc = encoding::json::object({{string("a"), doc}});
    }
    const Docs d{doc, encoding::json()};
    std::string text, js, read;
    small_stack::on_stack([&] {
        io::buffer out;
        slog::logger(slog::options{.out = out}).info("m", "doc", doc, "d", d);
        text = slog_test::text_of(out);
        out.clear();
        slog::logger(slog::options{.out = out, .json = true}).info("m", "doc", doc, "d", d);
        js = slog_test::text_of(out);
        std::vector<std::string> reads;
        slog::logger(slog::options{.handler = slog::handler(Reader{&reads})}).info("m", "doc", doc, "d", d);
        for (const std::string& r : reads) {
            read += r;
        }
    }, 128 * 1024);
    for (const std::string* s : {&text, &js, &read}) {
        EXPECT_GT(s->size(), 2 * 5 * Depth);   // both forms written whole: {"a": at every level, twice
        EXPECT_EQ(s->find("s3cr3tdeep"), std::string::npos) << s->substr(0, 200);
        EXPECT_NE(s->find("[REDACTED]"), std::string::npos) << s->substr(s->size() > 200 ? s->size() - 200 : 0);
    }
}
