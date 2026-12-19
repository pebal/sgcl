//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// slog's behaviour beside the formats (oracle.cpp): levels and level_var,
// the logger as a value, one write per record, the buffered batches, a
// failed write, the source, the local time, the handlers of the program
// and memory with the record's views and clone(), the kinds of values,
// the default logger, sampling. A sink that fails after part of a line
// (tests/slog/common.h CutSink), at every byte of three records: what
// lies in it read by a reader of the text handler's lines written from
// its page, and the JSON handler's by python3's json (inventory 1273,
// slog.1).
#include <tests/slog/common.h>
#include <tests/common/eventually.h>
#include <tests/encoding/document_values.h>
#include <sgcl/net.h>
#include <sgcl/encoding.h>

#if !defined(_WIN32)
#include <tests/common/capped_run.h>
#endif
#include <tests/common/temp_dir.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <optional>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

using namespace std::chrono_literals;
using slog_test::text_of;

namespace {
    // A writer that counts its writes and keeps what they wrote
    struct Counting {
    public:
        using families = sgcl::families<io::family::writer>;

        std::atomic<int> writes{0};
        std::string bytes;

        expected<size_t, io::error> write(span<const byte> d) {
            bytes.append(reinterpret_cast<const char*>(d.data()), d.size());
            ++writes;   // after the bytes: a reader that saw the count sees them
            return d.size();
        }
    };

    struct Failing {
    public:
        using families = sgcl::families<io::family::writer>;

        expected<size_t, io::error> write(span<const byte>) {
            return unexpected(io::error(std::make_error_code(std::errc::broken_pipe), "write"));
        }
    };

    size_t lines_in(const std::string& s) {
        size_t n = 0;
        for (char c : s) {
            n += c == '\n';
        }
        return n;
    }

    struct Req {
        int id = 5;
        string path = "/a";

        void describe(field_list& f) {
            f.add("id", id);
            f.add("path", path);
        }
    };

    // A type that makes its text as a string of the library, and one as
    // a std::string, and one that writes itself (format_value)
    struct Tagged {
        int n;

        string to_text() const {
            return string("tag-") + string(std::to_string(n));
        }
    };

    struct Named {
        std::string to_string() const {
            return "named value";
        }
    };

    // Types whose to_text() gives a view of text they keep, alone and beside
    // a to_string(): to_text's text, copied into the record (DESIGN 985)
    struct ViewTagged {
        std::string_view to_text() const {
            return "view-tag";
        }
    };

    struct ViewTaggedAndNamed {
        std::string_view to_text() const {
            return "view-both";
        }

        string to_string() const {
            return string("from-to-string");
        }
    };

    struct Point {
        int x, y;
    };

    void format_value(txt::format_sink& out, const Point& p, const txt::format_spec&) {
        out.put('(');
        auto x = std::to_string(p.x);
        out.put(x.data(), x.size());
        out.put(',');
        auto y = std::to_string(p.y);
        out.put(y.data(), y.size());
        out.put(')');
    }

    // A handler of the program: what it was given
    struct Collect {
        using families = sgcl::families<slog::family::handler>;   // DESIGN 783: a handler of the program's declares the family
        std::vector<std::string> messages;
        slog::level least = slog::level::debug;

        void handle(const slog::record& r) const {
            const_cast<Collect*>(this)->messages.emplace_back(r.message().data(), r.message().size());
        }

        bool enabled(slog::level l) const {
            return int(l) >= int(least);
        }
    };

    // The part of a line after " msg=", without the new line
    std::string after_msg(const std::string& line) {
        auto at = line.find(" msg=");
        auto end = line.find('\n', at);
        return at == std::string::npos ? line : line.substr(at + 5, end - at - 5);
    }
}

TEST(Slog_Tests, LevelsAndEnabled) {
    io::buffer out;
    auto lg = slog::logger(out, slog::level::warn);
    EXPECT_FALSE(lg.enabled(slog::level::info));
    EXPECT_TRUE(lg.enabled(slog::level::warn));
    EXPECT_TRUE(lg.enabled(slog::level(5)));
    lg.info("dropped");
    lg.debug("dropped");
    lg.warn("kept");
    lg.error("kept too");
    lg.log(slog::level(6), "between");
    auto text = text_of(out);
    EXPECT_EQ(lines_in(text), 3u);
    EXPECT_NE(text.find("level=WARN msg=kept\n"), std::string::npos);
    EXPECT_NE(text.find("level=ERROR msg=\"kept too\"\n"), std::string::npos);
    EXPECT_NE(text.find("level=WARN+2 msg=between\n"), std::string::npos);
}

TEST(Slog_Tests, ALevelVarChangesEveryLoggerMadeWithIt) {
    io::buffer out;
    slog::level_var least(slog::level::error);
    auto a = slog::logger(slog::options{.out = out, .level_var = least});
    auto b = a.with("who", "b");
    a.info("no");
    b.warn("no");
    EXPECT_EQ(lines_in(text_of(out)), 0u);
    least.set(slog::level::debug);
    EXPECT_EQ(least.get(), slog::level::debug);
    a.debug("yes");
    b.info("yes");
    EXPECT_EQ(lines_in(text_of(out)), 2u);
    // a logger made without the variable keeps its fixed level
    auto c = slog::logger(out, slog::level::error);
    least.set(slog::level::debug);
    EXPECT_FALSE(c.enabled(slog::level::info));
}

TEST(Slog_Tests, ALoggerIsAValue) {
    io::buffer out;
    auto base = slog::logger(out);
    auto child = base.with("service", "api");
    auto grouped = base.group("req");
    base.info("base", "k", 1);
    child.info("child", "k", 1);
    grouped.info("grouped", "k", 1);
    auto text = text_of(out);
    EXPECT_NE(text.find("msg=base k=1\n"), std::string::npos);
    EXPECT_NE(text.find("msg=child service=api k=1\n"), std::string::npos);
    EXPECT_NE(text.find("msg=grouped req.k=1\n"), std::string::npos);
    // an empty group's name is no group
    out.clear();
    base.group("").info("m", "k", 1);
    EXPECT_NE(text_of(out).find("msg=m k=1\n"), std::string::npos);
    // a copy is the same logger
    auto copy = child;
    copy.warn("copy");
    EXPECT_NE(text_of(out).find("msg=copy service=api\n"), std::string::npos);
    static_assert(sizeof(slog::logger) == sizeof(void*));
    static_assert(sgcl::req::handle<slog::logger>);
}

TEST(Slog_Tests, ARecordIsOneWriteOfOneLine) {
    sgcl::tracked_ptr<Counting> w = make_tracked<Counting>();
    auto lg = slog::logger(w);
    for (int i = 0; i < 10; ++i) {
        lg.info("line", "i", i, "text", "a b c", "more", 1.5);
    }
    auto js = slog::logger(slog::options{.out = w, .json = true});
    for (int i = 0; i < 5; ++i) {
        js.info("line", "i", i);
    }
    EXPECT_EQ(w->writes.load(), 15);
    EXPECT_EQ(lines_in(w->bytes), 15u);
}

TEST(Slog_Tests, BufferedLinesWaitForTheBatch) {
    sgcl::tracked_ptr<Counting> w = make_tracked<Counting>();
    auto lg = slog::logger(slog::options{.out = w, .buffered = true});
    for (int i = 0; i < 10; ++i) {
        lg.info("batched", "i", i);
    }
    EXPECT_EQ(w->writes.load(), 0);
    lg.flush();
    EXPECT_EQ(w->writes.load(), 1);
    EXPECT_EQ(lines_in(w->bytes), 10u);
    // a warn writes its batch at once, itself included
    lg.info("before");
    lg.warn("now");
    EXPECT_EQ(w->writes.load(), 2);
    EXPECT_EQ(lines_in(w->bytes), 12u);
    // a full batch is written before the line that does not fit
    std::string big(1000, 'x');
    for (int i = 0; i < 40; ++i) {
        lg.info("big", "x", big);
    }
    EXPECT_GE(w->writes.load(), 3);
    lg.flush();
    EXPECT_EQ(lines_in(w->bytes), 52u);
    // a line longer than a batch is written alone
    std::string huge(40000, 'y');
    lg.info("huge", "y", huge);
    lg.flush();
    EXPECT_EQ(lines_in(w->bytes), 53u);
    // the loggers made from it share its batches
    auto child = lg.with("c", 1);
    child.info("one");
    lg.info("two");
    int before = w->writes.load();
    child.flush();
    EXPECT_EQ(w->writes.load(), before + 1);
    EXPECT_EQ(lines_in(w->bytes), 55u);
}

TEST(Slog_Tests, AWorkerWritesItsBatchBeforeItSleeps) {
    sgcl::tracked_ptr<Counting> w = make_tracked<Counting>();
    auto lg = slog::logger(slog::options{.out = w, .buffered = true});
    async::spawn([lg]() -> async::task<> {
        for (int i = 0; i < 5; ++i) {
            lg.info("from a task", "i", i);
        }
        co_return;
    }).wait();
    // the worker goes to sleep once it has nothing to run
    (void)test_wait::eventually([&] { return w->writes.load() != 0; });   // the count first: the bytes are the writer's until its write is done
    EXPECT_EQ(lines_in(w->bytes), 5u);
    EXPECT_EQ(w->writes.load(), 1);
}

TEST(Slog_Tests, AFailedWriteIsCounted) {
    sgcl::tracked_ptr<Failing> w = make_tracked<Failing>();
    auto lg = slog::logger(w);
    lg.info("lost");
    lg.info("lost too");
    EXPECT_EQ(lg.dropped(), 2u);
    auto b = slog::logger(slog::options{.out = w, .buffered = true});
    b.info("a");
    b.info("b");
    b.flush();
    EXPECT_EQ(b.dropped(), 2u);
}

TEST(Slog_Tests, SourceIsWhereTheCallIs) {
    io::buffer out;
    auto lg = slog::logger(slog::options{.out = out, .source = true});
    const auto here = std::source_location::current();
    lg.info("m");
    auto text = text_of(out);
    std::string want = std::string("source=") + here.file_name() + ":" + std::to_string(here.line() + 1) + " msg=m\n";
    EXPECT_NE(text.find(want), std::string::npos) << text;
    out.clear();
    auto js = slog::logger(slog::options{.out = out, .json = true, .source = true});
    const auto there = std::source_location::current();
    js.info("m");
    auto json = encoding::json::parse(string(text_of(out)));
    ASSERT_TRUE(json.has_value());
    EXPECT_EQ(std::string(exact_string((*json)["source"]["file"])->as_string_view()), there.file_name());
    EXPECT_EQ(exact_int((*json)["source"]["line"]), int64_t(there.line() + 1));
    EXPECT_FALSE(exact_string((*json)["source"]["function"])->empty());
}

TEST(Slog_Tests, TheTimeIsLocalUnlessUtc) {
    io::buffer out;
    slog::logger(out).info("m");
    auto text = text_of(out);
    // time=YYYY-MM-DDTHH:MM:SS.mmm then Z or +hh:mm, as the zone says now
    auto offset = time::now().offset();
    std::string zone = offset == sgcl::duration() ? "Z" : "";
    if (zone.empty()) {
        auto s = time::now().to_string();
        zone = std::string(s.data() + s.size() - 6, 6);
    }
    ASSERT_GT(text.size(), 29u + zone.size());
    EXPECT_EQ(text.substr(5 + 23, zone.size()), zone) << text;
    out.clear();
    slog::logger(slog::options{.out = out, .utc = true}).info("m");
    EXPECT_EQ(text_of(out)[5 + 23], 'Z');
}

TEST(Slog_Tests, TheKindsOfValues) {
    io::buffer out;
    auto lg = slog::logger(out);
    std::string s = "std string";
    std::string_view v = "a view";
    string ss = "sgcl string";
    lg.info("m", "s", s, "v", v, "ss", ss, "sl", string_slice(ss), "c", "literal");
    EXPECT_EQ(after_msg(text_of(out)), "m s=\"std string\" v=\"a view\" ss=\"sgcl string\" sl=\"sgcl string\" c=literal");
    out.clear();
    lg.info("m", "i8", int8_t(-5), "u8", uint8_t(200), "i16", short(-3), "u", 7u, "f", 2.5f, "b", false, "ms", 250ms, "null", nullptr);
    EXPECT_EQ(after_msg(text_of(out)), "m i8=-5 u8=200 i16=-3 u=7 f=2.5 b=false ms=250ms null=<nil>");
    out.clear();
    lg.info("m", "some", optional<int>(4), "none", optional<string>(), "opt", optional<string>(string("x y")));
    EXPECT_EQ(after_msg(text_of(out)), "m some=4 none=<nil> opt=\"x y\"");
    out.clear();
    auto ioe = io::error(std::make_error_code(std::errc::no_such_file_or_directory), "open", "log.txt");
    auto ec = std::make_error_code(std::errc::broken_pipe);
    lg.error("m", "err", ioe, "ec", ec);
    EXPECT_EQ(after_msg(text_of(out)), "m err=\"" + std::string(ioe.message().data(), ioe.message().size()) + "\" ec=\"" + ec.message() + "\"");
    out.clear();
    std::exception_ptr none;
    std::exception_ptr thrown;
    try {
        throw std::runtime_error("bad thing");
    } catch (...) {
        thrown = std::current_exception();
    }
    lg.error("m", "x", thrown, "none", none);
    EXPECT_EQ(after_msg(text_of(out)), "m x=\"std::runtime_error: bad thing\" none=<nil>");
    out.clear();
    lg.info("m", "t", Tagged{3}, "n", Named(), "p", Point{1, -2});
    EXPECT_EQ(after_msg(text_of(out)), "m t=tag-3 n=\"named value\" p=(1,-2)");
    out.clear();
    auto ep = net::endpoint(net::ip_address::v6({0x20, 0x01, 0x0d, 0xb8, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1}), 443);
    auto ip = net::ip_address::v4(10, 0, 0, 1);
    lg.info("m", "remote", ep, "ip", ip, "net", net::ip_network(ip, 8), "bad", net::endpoint());
    EXPECT_EQ(after_msg(text_of(out)), "m remote=[2001:db8::1]:443 ip=10.0.0.1 net=10.0.0.1/8 bad=\"invalid AddrPort\"");
}

// A to_text() giving a std::string_view is a text of the type's own, as one
// giving a string is: the record prints to_text's text, also beside a
// to_string()
TEST(Slog_Tests, AToTextGivingAViewIsTheTypesText) {
    static_assert(slog::detail::category_of<ViewTagged>() == slog::detail::Category::ToText);
    static_assert(slog::detail::category_of<ViewTaggedAndNamed>() == slog::detail::Category::ToText);
    static_assert(slog::detail::category_of<Tagged>() == slog::detail::Category::ToText);
    io::buffer out;
    auto lg = slog::logger(out);
    lg.info("m", "vt", ViewTagged(), "vb", ViewTaggedAndNamed());
    EXPECT_EQ(after_msg(text_of(out)), "m vt=view-tag vb=view-both");
}

TEST(Slog_Tests, GroupsAndAttrs) {
    io::buffer out;
    auto lg = slog::logger(out);
    lg.info("m", slog::group("req", "id", 5, "path", "/a"), "k", 1, slog::group("peer", slog::group("addr", "port", 443)));
    EXPECT_EQ(after_msg(text_of(out)), "m req.id=5 req.path=/a k=1 peer.addr.port=443");
    out.clear();
    lg.with(slog::group("ctx", "user", "ala")).info("m");
    EXPECT_EQ(after_msg(text_of(out)), "m ctx.user=ala");
}

TEST(Slog_Tests, MessagesOfEveryTextType) {
    io::buffer out;
    auto lg = slog::logger(out);
    std::string a = "from std";
    string b = "from sgcl";
    const char* c = "from pointer";
    lg.info(a);
    lg.info(b);
    lg.info(c);
    lg.info(string_slice(b));
    auto text = text_of(out);
    EXPECT_NE(text.find("msg=\"from std\"\n"), std::string::npos);
    EXPECT_NE(text.find("msg=\"from sgcl\"\n"), std::string::npos);
    EXPECT_NE(text.find("msg=\"from pointer\"\n"), std::string::npos);
    EXPECT_EQ(lines_in(text), 4u);
}

TEST(Slog_Tests, MemoryKeepsTheRecordsAsTrees) {
    slog::memory mem;
    auto lg = slog::logger(mem, slog::level::debug);
    {
        auto req = Req{9, "/copied"};
        string text = "temporary text";
        lg.with("service", "api").group("http").with("id", 42).debug("request", "text", text, "req", req, "d", 2s);
    }
    lg.info("second");
    collector::force_collect(true);
    auto records = mem.records();
    ASSERT_EQ(records.size(), 2u);
    const auto& r = records[0];
    EXPECT_EQ(r.level(), slog::level::debug);
    EXPECT_EQ(std::string_view(r.message().data(), r.message().size()), "request");
    ASSERT_EQ(r.size(), 2u);
    auto it = r.begin();
    auto first = *it;
    EXPECT_EQ(std::string_view(first.key().data(), first.key().size()), "service");
    EXPECT_EQ(first.value().type(), slog::value::kind::string);
    EXPECT_EQ(first.value().as_string(), string("api"));
    auto http = *++it;
    EXPECT_EQ(http.value().type(), slog::value::kind::group);
    std::vector<std::string> keys;
    for (auto a : http.value().as_group()) {
        keys.emplace_back(a.key().data(), a.key().size());
    }
    EXPECT_EQ(keys, (std::vector<std::string>{"id", "text", "req", "d"}));
    EXPECT_EQ(http.value().text(), string("[id=42 text=temporary text req=[id=9 path=/copied] d=2s]"));
    EXPECT_EQ(http.value().json(), string("{\"id\":42,\"text\":\"temporary text\",\"req\":{\"id\":9,\"path\":\"/copied\"},\"d\":2000000000}"));
    for (auto a : http.value().as_group()) {
        if (std::string_view(a.key().data(), a.key().size()) == "id") {
            EXPECT_EQ(a.value().as_int(), 42);
            EXPECT_THROW((void)a.value().as_string(), std::logic_error);
        }
        if (std::string_view(a.key().data(), a.key().size()) == "d") {
            EXPECT_EQ(a.value().as_duration(), sgcl::duration(2s));
        }
    }
    EXPECT_EQ(records[1].size(), 0u);   // a logger without with() and group()
    mem.clear();
    EXPECT_EQ(mem.size(), 0u);
}

TEST(Slog_Tests, TheAttributesAreARangeOfTheirOwnName) {
    // A record and a group's value give their attributes as slog::attrs,
    // a type a program can name, and not one of detail
    static_assert(std::is_same_v<decltype(std::declval<const slog::record&>().begin()), slog::attrs::iterator>);
    static_assert(std::is_same_v<decltype(std::declval<const slog::record&>().end()), slog::attrs::iterator>);
    static_assert(std::is_same_v<decltype(std::declval<const slog::value&>().as_group()), slog::attrs>);
    static_assert(std::input_iterator<slog::attrs::iterator>);
    slog::memory mem;
    slog::logger(mem).group("g").info("m", "a", 1, "b", 2);
    slog::attrs group = (*mem.records()[0].begin()).value().as_group();
    EXPECT_EQ(group.size(), 2u);
    EXPECT_FALSE(group.empty());
    slog::attrs none;
    EXPECT_TRUE(none.empty());
    EXPECT_EQ(none.size(), 0u);
    EXPECT_TRUE(none.begin() == none.end());
}

TEST(Slog_Tests, AHandlerOfTheProgram) {
    // a handler of the program's is made with make_tracked (an lvalue of a
    // plain object does not bind, DESIGN 783)
    tracked_ptr<Collect> c = make_tracked<Collect>();
    auto lg = slog::logger(c, slog::level::debug);
    lg.debug("one");
    lg.info("two", "k", 1);
    ASSERT_EQ(c->messages.size(), 2u);
    c->least = slog::level::warn;   // its enabled() is asked
    EXPECT_FALSE(lg.enabled(slog::level::info));
    lg.info("three");
    EXPECT_EQ(c->messages.size(), 2u);
    // by tracked_ptr
    tracked_ptr<Collect> held = make_tracked<Collect>();
    auto by_ptr = slog::logger(held);
    by_ptr.info("held");
    EXPECT_EQ(held->messages.size(), 1u);
    // a record's time, level and attributes as the handler sees them
    struct Check {
        using families = sgcl::families<slog::family::handler>;   // DESIGN 783: a handler of the program's declares the family
        int* seen;

        void handle(const slog::record& r) const {
            ++*seen;
            EXPECT_EQ(r.level(), slog::level::warn);
            EXPECT_TRUE(r.has_source());
            EXPECT_GT(r.source().line(), 0u);
            EXPECT_GT(r.time().unix_seconds(), 1700000000);
            size_t n = 0;
            for (auto a : r) {
                (void)a;
                ++n;
            }
            EXPECT_EQ(n, 2u);
        }
    };
    int seen = 0;
    slog::logger(slog::options{.handler = Check{&seen}, .source = true}).warn("m", "a", 1, "b", "two");
    EXPECT_EQ(seen, 1);
}

TEST(Slog_Tests, TheDefaultLogger) {
    io::buffer out;
    auto before = slog::default_logger();
    slog::set_default(slog::logger(out, slog::level::debug));
    slog::debug("d", "k", 1);
    slog::info("i");
    slog::warn("w");
    slog::error("e");
    slog::set_default(before);
    slog::info("to stderr, not the buffer");
    auto text = text_of(out);
    EXPECT_EQ(lines_in(text), 4u);
    EXPECT_NE(text.find("level=DEBUG msg=d k=1\n"), std::string::npos);
}

TEST(Slog_Tests, ALineMadeWhileAnotherIsMade) {
    // a value whose text logs: the inner record has lines of its own
    struct Loud {
        const slog::logger* lg;

        string to_text() const {
            lg->info("inner", "k", 1);
            return string("loud");
        }
    };
    io::buffer out;
    auto lg = slog::logger(out);
    lg.info("outer", "v", Loud{&lg});
    auto text = text_of(out);
    EXPECT_EQ(lines_in(text), 2u);
    EXPECT_NE(text.find("msg=inner k=1\n"), std::string::npos);
    EXPECT_NE(text.find("msg=outer v=loud\n"), std::string::npos);
}

TEST(Slog_Tests, SamplingKeepsTheFirstThenEveryNth) {
    slog_test::FixedTime at(1790604301123456789);
    io::buffer out;
    auto lg = slog::logger(slog::options{.out = out, .utc = true, .sample_first = 2, .sample_then = 3, .sample_per = 1s});
    for (int i = 0; i < 10; ++i) {
        lg.info("same", "i", i);
    }
    lg.info("other");
    auto text = text_of(out);
    // 1, 2, then 5 and 8 of the ten; "other" counted apart
    EXPECT_EQ(lines_in(text), 5u);
    EXPECT_NE(text.find("msg=same i=4\n"), std::string::npos);
    EXPECT_NE(text.find("msg=same i=7\n"), std::string::npos);
    EXPECT_EQ(text.find("msg=same i=2\n"), std::string::npos);
    // the next window: the six left out said first, then the record
    out.clear();
    at.clock.advance(1s);
    lg.info("same", "i", 10);
    text = text_of(out);
    EXPECT_EQ(lines_in(text), 2u);
    EXPECT_NE(text.find("level=WARN msg=\"records sampled out\" count=6\n"), std::string::npos) << text;
    EXPECT_NE(text.find("msg=same i=10\n"), std::string::npos);
}

TEST(Slog_Tests, ManyAttributesAndDeepGroups) {
    io::buffer out;
    auto lg = slog::logger(slog::options{.out = out, .json = true});
    lg.info("m", "a", 1, "b", 2, "c", 3, "d", 4, "e", 5, "f", 6, "g", 7, "h", 8, "i", 9, "j", 10, "k", 11, "l", 12, "m", 13,
            "n", 14, "o", 15, "p", 16, "q", 17, "r", 18, "s", 19, "t", 20);
    auto json = encoding::json::parse(string(text_of(out)));
    ASSERT_TRUE(json.has_value());
    EXPECT_EQ(exact_int((*json)["t"]), 20);
    out.clear();
    auto deep = lg;
    for (int i = 0; i < 20; ++i) {
        deep = deep.group("g").with("i", i);
    }
    deep.info("m", "last", true);
    json = encoding::json::parse(string(text_of(out)));
    ASSERT_TRUE(json.has_value()) << text_of(out);
    auto node = (*json)["g"];
    for (int i = 1; i < 20; ++i) {
        node = node["g"];
    }
    EXPECT_EQ(exact_int(node["i"]), 19);
    EXPECT_TRUE(exact_bool(node["last"]));
}

// --- a value written through a view (slog::value(v, view)) ---

namespace {
    struct Login {
        string user;
        string password;
        int attempts = 0;

        void describe(field_list& f) {
            f.add("user", user);
            f.add("password", password);
            f.add("attempts", attempts);
        }
    };
}

TEST(SlogMapper_Tests, AValueThroughAView) {
    auto public_view = mapper_view<Login>({{"user", &Login::user}, {"tries", [](const Login& l) { return l.attempts + 1; }}});
    Login l{string("ala"), string("secret"), 2};
    auto [text, js] = slog_test::both([&](slog::logger lg) {
        lg.info("m", "login", slog::value(l, public_view));
    });
    EXPECT_EQ(after_msg(text), "m login.user=ala login.tries=3");
    EXPECT_NE(js.find("\"login\":{\"user\":\"ala\",\"tries\":3}"), std::string::npos) << js;
    EXPECT_EQ(js.find("secret"), std::string::npos);
    // the default view logs every field; the default redaction hides the
    // password's value (DESIGN 625), a logger without it does not
    io::buffer out;
    slog::logger(out).info("m", "login", l);
    EXPECT_NE(text_of(out).find("login.password=[REDACTED]"), std::string::npos);
    out.clear();
    slog::logger(slog::options{.out = out, .redact = {}}).info("m", "login", l);
    EXPECT_NE(text_of(out).find("login.password=secret"), std::string::npos);
    // kept by with(): the view's fields copied
    out.clear();
    slog::logger(out).with("login", slog::value(l, public_view)).info("m");
    EXPECT_EQ(after_msg(text_of(out)), "m login.user=ala login.tries=3");
    // a view of one value: its text
    auto by_user = mapper_view<Login>([](const Login& x) { return x.user; });
    out.clear();
    slog::logger(out).info("m", "who", slog::value(l, by_user));
    EXPECT_EQ(after_msg(text_of(out)), "m who=ala");
    // a handler's value: a group of the view's fields
    slog::value v(l, public_view);
    EXPECT_EQ(v.type(), slog::value::kind::group);
    EXPECT_EQ(v.json(), "{\"user\":\"ala\",\"tries\":3}");
}

namespace {
    // A line of the text handler read as its page writes it (docs/sgcl/slog/
    // README.md, "The formats", Go's TextHandler): pairs key=value one space
    // apart and a line feed at the end; a key or a value bare (one byte or
    // more, none of them a space, `=`, `"` or a control) or in the quotes of
    // Go's strconv.Quote (closed, no control inside, the escapes \a \b \f \n
    // \r \t \v \\ \" \xHH \uHHHH \UHHHHHHHH); the first three keys time,
    // level and msg, which the handler always writes. The keys in order, or
    // nothing for a line the handler does not write
    std::optional<std::vector<std::string>> text_record(std::string_view line) {
        std::vector<std::string> keys;
        size_t i = 0;
        auto control = [](char c) { return uint8_t(c) < 0x20 || uint8_t(c) == 0x7f; };
        auto hex_digit = [](char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'); };
        auto token = [&](std::string& out) {
            const size_t start = i;
            if (i < line.size() && line[i] == '"') {
                for (++i; i < line.size() && line[i] != '"'; ++i) {
                    if (control(line[i])) {
                        return false;
                    }
                    if (line[i] == '\\') {
                        if (++i == line.size()) {
                            return false;
                        }
                        const char e = line[i];
                        const size_t digits = e == 'x' ? 2 : e == 'u' ? 4 : e == 'U' ? 8 : 0;
                        if (digits == 0 && std::string_view("abfnrtv\\\"").find(e) == std::string_view::npos) {
                            return false;
                        }
                        for (size_t k = 0; k < digits; ++k) {
                            if (++i == line.size() || !hex_digit(line[i])) {
                                return false;
                            }
                        }
                    }
                }
                if (i == line.size()) {
                    return false;
                }
                ++i;   // the closing quote
            } else {
                while (i < line.size() && line[i] != ' ' && line[i] != '=' && line[i] != '"' && !control(line[i])) {
                    ++i;
                }
                if (i == start) {
                    return false;
                }
            }
            out.assign(line.substr(start, i - start));
            return true;
        };
        for (;;) {
            std::string key, value;
            if (!token(key) || i == line.size() || line[i] != '=') {
                return std::nullopt;
            }
            ++i;
            if (!token(value)) {
                return std::nullopt;
            }
            keys.push_back(key);
            if (i < line.size() && line[i] == ' ') {
                ++i;
                continue;
            }
            if (i + 1 == line.size() && line[i] == '\n') {
                break;
            }
            return std::nullopt;
        }
        if (keys.size() < 3 || keys[0] != "time" || keys[1] != "level" || keys[2] != "msg") {
            return std::nullopt;
        }
        return keys;
    }

    // The lines of a stream, each with its line feed, and the bytes after
    // the last line feed apart
    std::pair<std::vector<std::string>, std::string> lines_and_rest(const std::string& s) {
        std::vector<std::string> out;
        size_t b = 0;
        for (size_t e = s.find('\n'); e != std::string::npos; e = s.find('\n', b)) {
            out.push_back(s.substr(b, e + 1 - b));
            b = e + 1;
        }
        return {out, s.substr(b)};
    }

    // Three records of the forms a line holds: a message and a value in
    // quotes, bare values, a group, an empty value, `=` in a message
    void three_records(const slog::logger& l) {
        l.info("server started", "port", 8080, "host", "a b");
        l.warn("disk", "free", 1024, slog::group("req", "id", 5));
        l.error("x=1", "k", "", "path", "/a");
    }

    // A sink cut at byte k of the three records' stream `all`, failing for
    // good or going on: what the sink must hold, the page's count of
    // records lost, and the logger's run
    struct CutRun {
        std::string taken;
        uint64_t dropped = 0;
        size_t cut_line = 0;   // the line the cut falls in
    };

    CutRun cut_run(const std::string& all, const std::vector<std::string>& lines, size_t k, bool goes_on, bool json) {
        sgcl::tracked_ptr<slog_test::CutSink> w = make_tracked<slog_test::CutSink>(k, goes_on);
        slog::logger lg(slog::options{.out = io::writer(w), .json = json, .utc = true});
        three_records(lg);
        CutRun r;
        r.taken = w->taken;
        r.dropped = lg.dropped();
        size_t start = 0;
        while (r.cut_line < lines.size() && start + lines[r.cut_line].size() <= k) {
            start += lines[r.cut_line].size();
            ++r.cut_line;
        }
        std::string want = all.substr(0, k);
        for (size_t m = r.cut_line + 1; goes_on && m < lines.size(); ++m) {
            want += lines[m];
        }
        EXPECT_EQ(r.taken, want) << "cut at " << k << (goes_on ? ", going on" : "");
        // dropped: the record cut and, when the sink failed for good, every
        // record after it (docs/sgcl/slog/logger/dropped.md)
        EXPECT_EQ(r.dropped, goes_on ? 1u : uint64_t(lines.size() - r.cut_line)) << "cut at " << k;
        return r;
    }
}

// The text handler over a sink that fails after part of a line, at every
// byte of three records, the sink failing for good or taking writes again
// after the failure. A sink failed for good: every record that reads is a
// line the handler wrote whole, and the cut line never reads as a record.
// A sink that goes on: the cut line's start and the next record's whole
// line can make one line of the page's grammar (keys time, level, msg, then
// the next record's time, level, msg as attributes), where the cut falls
// after a space or inside a key (inventory 1273, slog.1). That is a named
// difference, counted and printed, not refused: the text form has no frame
// a reader could check, a line is known whole only by its line feed, and
// the handler cannot take back bytes the sink took. What the page promises
// instead is the count: dropped counts the cut record
// (docs/sgcl/slog/logger/dropped.md says what a reader of the text form
// must not assume after it; the JSON form, next test, cannot merge so). The
// reader is the page's (text_record above)
TEST(Slog_Tests, ATextLineCutByItsSinkNeverReadsAsARecord) {
    slog_test::FixedTime at(int64_t(1767225600) * 1000000000);   // 2026-01-01T00:00:00Z
    io::buffer whole;
    three_records(slog::logger(slog::options{.out = whole, .utc = true}));
    const std::string all = text_of(whole);
    const auto [lines, none] = lines_and_rest(all);
    ASSERT_EQ(lines.size(), 3u) << all;
    ASSERT_TRUE(none.empty());
    for (const auto& l : lines) {
        ASSERT_TRUE(text_record(l)) << l;   // the reader takes what the handler writes
    }
    size_t merged_for_good = 0, merged_going_on = 0, cut_tails = 0, tails_without_feed = 0;
    std::string example;
    for (size_t k = 0; k < all.size(); ++k) {
        for (bool goes_on : {false, true}) {
            const CutRun r = cut_run(all, lines, k, goes_on, false);
            const auto [read, rest] = lines_and_rest(r.taken);
            for (const auto& l : read) {
                if (std::find(lines.begin(), lines.end(), l) == lines.end() && text_record(l)) {
                    ++(goes_on ? merged_going_on : merged_for_good);
                    if (example.empty()) {
                        example = "cut at byte " + std::to_string(k) + " of\n" + all + "the sink then going on, holding\n" + r.taken +
                                  "a line read as one record:\n" + l;
                    }
                }
            }
            if (!rest.empty()) {
                ++cut_tails;
                EXPECT_FALSE(text_record(rest)) << rest;   // no line feed: no record
                tails_without_feed += bool(text_record(rest + "\n"));
            }
        }
    }
    std::printf("[ cut text lines ] %zu cuts; the named difference: %zu cut lines read as one record with the next "
                "where the sink went on (each counted in dropped); %zu cut tails of which %zu would read as a record "
                "with fewer pairs to a reader that took a line without its line feed\n",
                all.size() * 2, merged_going_on, cut_tails, tails_without_feed);
    EXPECT_EQ(merged_for_good, 0u) << "a cut line read as a record from a sink failed for good:\n" << example;
}

// The JSON handler over the same sinks, every line read by python3's json:
// a line that reads is one the handler wrote whole, or, at the end of the
// stream, one whose line feed alone was cut (every member there); a cut
// line, alone or followed by the next record, never reads
TEST(Slog_Tests, AJsonLineCutByItsSinkNeverReadsAsARecord) {
#if defined(_WIN32)
    GTEST_SKIP() << "python3 is run through tests/common/capped_run.h, POSIX only";
#else
    if (std::system("command -v python3 > /dev/null 2>&1") != 0) {
        GTEST_SKIP() << "no python3: its json reads the lines";
    }
    slog_test::FixedTime at(int64_t(1767225600) * 1000000000);
    io::buffer whole;
    three_records(slog::logger(slog::options{.out = whole, .json = true, .utc = true}));
    const std::string all = text_of(whole);
    const auto [lines, none] = lines_and_rest(all);
    ASSERT_EQ(lines.size(), 3u) << all;
    // every line of every cut stream, in hex, for one run of python3
    struct Line {
        std::string text;
        bool whole;
    };
    std::vector<Line> asked;
    for (const auto& l : lines) {
        asked.push_back({l, true});   // the handler's own lines first: they must read
    }
    for (size_t k = 0; k < all.size(); ++k) {
        for (bool goes_on : {false, true}) {
            const CutRun r = cut_run(all, lines, k, goes_on, true);
            const auto [read, rest] = lines_and_rest(r.taken);
            for (const auto& l : read) {
                asked.push_back({l, true});
            }
            if (!rest.empty()) {
                asked.push_back({rest, false});
            }
        }
    }
    const auto dir = sgcl_test::scratch_dir("slog_json_cut");
    {
        std::ofstream q(dir / "lines.txt", std::ios::binary);
        static const char* digits = "0123456789abcdef";
        for (const auto& l : asked) {
            std::string h;
            for (unsigned char c : l.text) {
                h += digits[c >> 4];
                h += digits[c & 15];
            }
            q << "x" << h << "\n";
        }
        std::ofstream(dir / "read.py", std::ios::binary) << "import json, sys\n"
                                                           "for q in open(sys.argv[1]):\n"
                                                           "    try:\n"
                                                           "        v = json.loads(bytes.fromhex(q.strip()[1:]).decode('utf-8'))\n"
                                                           "        print('ok' if isinstance(v, dict) else 'bad')\n"
                                                           "    except Exception:\n"
                                                           "        print('bad')\n";
    }
    const auto r = sgcl_test::run_capped("python3 -I '" + (dir / "read.py").string() + "' '" + (dir / "lines.txt").string() + "'", 120);
    ASSERT_FALSE(r.capped) << "a dropped query: python3 past its cap of 120 s";
    ASSERT_EQ(r.status, 0) << r.err;
    const auto [verdicts, tail] = lines_and_rest(r.out);
    ASSERT_EQ(verdicts.size(), asked.size());
    size_t read_whole = 0, read_without_feed = 0, refused = 0;
    for (size_t i = 0; i < asked.size(); ++i) {
        const bool ok = verdicts[i] == "ok\n";
        const auto& a = asked[i];
        if (!ok) {
            ++refused;
            EXPECT_TRUE(i >= lines.size()) << "the handler's own line refused: " << a.text;
            EXPECT_TRUE(std::find(lines.begin(), lines.end(), a.text) == lines.end()) << a.text;
            continue;
        }
        if (a.whole) {
            ++read_whole;
            EXPECT_TRUE(std::find(lines.begin(), lines.end(), a.text) != lines.end()) << "a cut line read as a record: " << a.text;
        } else {
            ++read_without_feed;
            EXPECT_TRUE(std::find(lines.begin(), lines.end(), a.text + "\n") != lines.end()) << "a cut line read as a record: " << a.text;
        }
    }
    std::printf("[ cut JSON lines ] python3's json over %zu lines: %zu whole lines read, %zu read whose line feed alone "
                "was cut, %zu refused; 0 dropped queries\n",
                asked.size(), read_whole, read_without_feed, refused);
#endif
}
