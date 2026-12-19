//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// slog's phase-1b additions: the attributes of a task (with_context) in its
// records and its children's; fanout over loggers of their own levels and
// formats; colour of the text lines; the os_log handler, its records read
// back from the system with `log show`.
#include <tests/slog/common.h>
#include <tests/common/eventually.h>
#include <sgcl/io.h>

#include <chrono>
#include <string>
#include <thread>

using namespace std::chrono_literals;
using slog_test::text_of;

namespace {
    // the line without its time, which varies
    std::string untimed(std::string s) {
        for (size_t at = s.find("time="); at != std::string::npos; at = s.find("time=", at)) {
            const size_t end = s.find(' ', at);
            s.erase(at, end - at + 1);
        }
        for (size_t at = s.find("\"time\":\""); at != std::string::npos; at = s.find("\"time\":\"", at)) {
            const size_t end = s.find("\",", at + 8);
            s.erase(at, end - at + 2);
        }
        return s;
    }
}

TEST(SlogContext_Tests, InTheTaskAndItsChildren) {
    io::buffer out;
    slog::logger log(out);
    auto task = [&]() -> async::task<> {
        log.info("before");
        co_await slog::with_context("request_id", 7, "user", "ada");
        log.info("set", "x", 1);
        auto child = [&]() -> async::task<> {
            log.info("child sees it");
            co_await slog::with_context("step", "child");
            log.info("child adds");
        };
        co_await child();
        log.info("the parent's own");
        auto body = [&]() -> async::task<> {   // named: the lambda outlives its coroutine
            log.info("spawned");
            co_return;
        };
        auto spawned = async::spawn(body());
        co_await spawned;
    };
    async::spawn(task()).wait();
    log.info("outside");
    EXPECT_EQ(untimed(text_of(out)),
              "level=INFO msg=before\n"
              "level=INFO msg=set request_id=7 user=ada x=1\n"
              "level=INFO msg=\"child sees it\" request_id=7 user=ada\n"
              "level=INFO msg=\"child adds\" request_id=7 user=ada step=child\n"
              "level=INFO msg=\"the parent's own\" request_id=7 user=ada\n"
              "level=INFO msg=spawned request_id=7 user=ada\n"
              "level=INFO msg=outside\n");
}

TEST(SlogContext_Tests, BeforeTheLoggersOwnAndOutsideItsGroups) {
    io::buffer text;
    io::buffer json;
    slog::logger t = slog::logger(text).with("svc", "api").group("req");
    slog::logger j = slog::logger(slog::options{.out = json, .json = true}).with("svc", "api").group("req");
    auto task = [&]() -> async::task<> {
        co_await slog::with_context("id", 3);
        t.info("m", "path", "/");
        j.info("m", "path", "/");
    };
    async::spawn(task()).wait();
    EXPECT_EQ(untimed(text_of(text)), "level=INFO msg=m id=3 svc=api req.path=/\n");
    EXPECT_EQ(untimed(text_of(json)), "{\"level\":\"INFO\",\"msg\":\"m\",\"id\":3,\"svc\":\"api\",\"req\":{\"path\":\"/\"}}\n");
}

TEST(SlogContext_Tests, AHandlerOfTheProgramGetsThemFirst) {
    slog::memory mem;
    slog::logger log = slog::logger(mem).with("own", 1);
    auto task = [&]() -> async::task<> {
        co_await slog::with_context("ctx", 2);
        log.info("m", "call", 3);
    };
    async::spawn(task()).wait();
    auto records = mem.records();
    ASSERT_EQ(records.size(), 1u);
    std::string keys;
    for (const slog::attr& a : records[0]) {
        keys += std::string(a.key().data(), a.key().size()) + ";";
    }
    EXPECT_EQ(keys, "ctx;own;call;");
}

TEST(SlogContext_Tests, SiblingsShareNothing) {
    // a logger of its own for each sibling: the two run at once, and an
    // io::buffer takes one thread at a time
    io::buffer out1;
    io::buffer out2;
    io::buffer out;
    slog::logger log1(out1);
    slog::logger log2(out2);
    slog::logger log(out);
    auto one = [](int n, slog::logger to) -> async::task<> {
        co_await slog::with_context("n", n);
        co_await async::sleep(1ms);
        to.info("m");
    };
    auto parent = [&]() -> async::task<> {
        auto a = async::spawn(one(1, log1));
        auto b = async::spawn(one(2, log2));
        co_await a;
        co_await b;
        log.info("parent");
    };
    async::spawn(parent()).wait();
    EXPECT_EQ(untimed(text_of(out1)), "level=INFO msg=m n=1\n");
    EXPECT_EQ(untimed(text_of(out2)), "level=INFO msg=m n=2\n");
    EXPECT_EQ(untimed(text_of(out)), "level=INFO msg=parent\n");
}

TEST(SlogFanout_Tests, EachByItsLevelAndFormat) {
    io::buffer debug_text;
    io::buffer warn_json;
    slog::logger log = slog::fanout({slog::logger(debug_text, slog::level::debug),
                                     slog::logger(slog::options{.out = warn_json, .level = slog::level::warn, .json = true})});
    EXPECT_TRUE(log.enabled(slog::level::debug));
    log.debug("d", "n", 1);
    log.info("i");
    log.warn("w", "n", 2);
    EXPECT_EQ(untimed(text_of(debug_text)), "level=DEBUG msg=d n=1\nlevel=INFO msg=i\nlevel=WARN msg=w n=2\n");
    EXPECT_EQ(untimed(text_of(warn_json)), "{\"level\":\"WARN\",\"msg\":\"w\",\"n\":2}\n");
}

TEST(SlogFanout_Tests, WithAndGroupReachEveryLogger) {
    io::buffer a;
    io::buffer b;
    slog::logger log = slog::fanout({slog::logger(a), slog::logger(slog::options{.out = b, .json = true})});
    slog::logger api = log.with("svc", "api").group("g");
    api.info("m", "k", 1);
    log.info("plain");
    EXPECT_EQ(untimed(text_of(a)), "level=INFO msg=m svc=api g.k=1\nlevel=INFO msg=plain\n");
    EXPECT_EQ(untimed(text_of(b)), "{\"level\":\"INFO\",\"msg\":\"m\",\"svc\":\"api\",\"g\":{\"k\":1}}\n{\"level\":\"INFO\",\"msg\":\"plain\"}\n");
}

TEST(SlogFanout_Tests, LevelsAndEdges) {
    io::buffer a;
    slog::logger log = slog::fanout({slog::logger(a, slog::level::error)});
    EXPECT_FALSE(log.enabled(slog::level::warn));
    EXPECT_TRUE(log.enabled(slog::level::error));
    log.warn("dropped");
    EXPECT_EQ(text_of(a), "");
    slog::logger none = slog::fanout({});
    EXPECT_FALSE(none.enabled(slog::level::error));
    none.error("nowhere");
    none.flush();
    EXPECT_EQ(none.dropped(), 0u);
    // a fanout of fanouts, a handler among the loggers
    slog::memory mem;
    io::buffer b;
    slog::logger nested = slog::fanout({slog::fanout({slog::logger(mem)}), slog::logger(b)});
    nested.info("both", "x", 1);
    EXPECT_EQ(mem.size(), 1u);
    EXPECT_EQ(untimed(text_of(b)), "level=INFO msg=both x=1\n");
    // the task's attributes in each
    auto task = [&]() -> async::task<> {
        co_await slog::with_context("id", 9);
        nested.info("ctx");
    };
    async::spawn(task()).wait();
    EXPECT_NE(text_of(b).find("msg=ctx id=9"), std::string::npos);
    EXPECT_EQ(mem.size(), 2u);
}

TEST(SlogFanout_Tests, DroppedAndFlushOfEach) {
    struct Failing {
    public:
        using families = sgcl::families<io::family::writer>;

        expected<size_t, io::error> write(span<const byte>) {
            return unexpected(io::error(std::make_error_code(std::errc::broken_pipe), "write"));
        }
    };
    sgcl::tracked_ptr<Failing> f = make_tracked<Failing>();
    io::buffer ok;
    slog::logger log = slog::fanout({slog::logger(f), slog::logger(slog::options{.out = ok, .buffered = true})});
    log.info("one");
    log.info("two");
    log.flush();
    EXPECT_EQ(log.dropped(), 2u);
    EXPECT_EQ(untimed(text_of(ok)), "level=INFO msg=one\nlevel=INFO msg=two\n");
}

TEST(SlogColor_Tests, TheTextColouredOnATerminal) {
    io::pty p = io::open_pty().value();
    io::file terminal = p.terminal();
    const char* term = std::getenv("TERM");
    const char* no_color = std::getenv("NO_COLOR");
    std::string saved_term = term ? term : "";
    std::string saved_no = no_color ? no_color : "";
    ::setenv("TERM", "xterm-256color", 1);
    ::unsetenv("NO_COLOR");
    slog::logger log(slog::options{.out = terminal, .color = true});
    ::setenv("NO_COLOR", "1", 1);
    slog::logger plain(slog::options{.out = terminal, .color = true});
    term ? (void)::setenv("TERM", saved_term.c_str(), 1) : (void)::unsetenv("TERM");
    no_color ? (void)::setenv("NO_COLOR", saved_no.c_str(), 1) : (void)::unsetenv("NO_COLOR");
    log.warn("disk low", "free", "1 GB", "path", "/");
    plain.info("p");
    std::string screen;
    while (screen.find("msg=p") == std::string::npos) {
        byte b[512];
        auto n = p.read(span<byte>(b, sizeof b));
        ASSERT_TRUE(n && *n > 0);
        screen.append(reinterpret_cast<const char*>(b), *n);
    }
    EXPECT_NE(screen.find("\x1b[2mlevel=\x1b[0m\x1b[33mWARN\x1b[0m \x1b[2mmsg=\x1b[0m\"disk low\" \x1b[2mfree=\x1b[0m\"1 GB\" \x1b[2mpath=\x1b[0m/"),
              std::string::npos) << screen;
    EXPECT_NE(screen.find("\x1b[2mtime=\x1b[0m\x1b[2m"), std::string::npos);
    EXPECT_NE(screen.find("level=INFO msg=p"), std::string::npos);   // NO_COLOR at its making: plain
}

TEST(SlogColor_Tests, PlainWhereNoColourIsShown) {
    io::buffer out;
    slog::logger log(slog::options{.out = out, .color = true});
    log.error("e", "k", "v");
    EXPECT_EQ(untimed(text_of(out)), "level=ERROR msg=e k=v\n");
    io::buffer json;
    slog::logger j(slog::options{.out = json, .json = true, .color = true});
    j.info("m");
    EXPECT_EQ(text_of(json).find('\x1b'), std::string::npos);
}

TEST(SlogColor_Tests, EveryLevelsColour) {
    for (auto [l, code] : {std::pair{slog::level::debug, "\x1b[90m"}, std::pair{slog::level::info, "\x1b[32m"},
                           std::pair{slog::level::warn, "\x1b[33m"}, std::pair{slog::level::error, "\x1b[1;31m"},
                           std::pair{slog::level(12), "\x1b[1;31m"}}) {
        slog::detail::Lines w;
        std::string line = "time=t level=X msg=\"a \\\"q\\\" b\" k=\"x=y\" bare\n";
        w.line.put(line.data(), line.size());
        slog::detail::colorize_text(w, l);
        std::string got(w.line.data(), w.line.size());
        EXPECT_NE(got.find(std::string("\x1b[2mlevel=\x1b[0m") + code + "X\x1b[0m"), std::string::npos) << got;
        EXPECT_NE(got.find("\x1b[2mmsg=\x1b[0m\"a \\\"q\\\" b\""), std::string::npos) << got;
        EXPECT_NE(got.find("\x1b[2mk=\x1b[0m\"x=y\""), std::string::npos) << got;
        EXPECT_NE(got.find(" bare\n"), std::string::npos) << got;
    }
}

#if defined(__APPLE__)
TEST(SlogOsLog_Tests, IntoTheSystemsLog) {
    const std::string token = "sgcl-oslog-" + std::to_string(io::pid()) + "-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());
    slog::os_log_handler h("com.sgcl.tests", "slog");
    EXPECT_EQ(h.subsystem(), "com.sgcl.tests");
    EXPECT_EQ(h.category(), "slog");
    EXPECT_TRUE(h.enabled(slog::level::error));
    slog::logger log(h);
    log.error(string(token), "code", 7, "where", "a b");
    log.warn(string(token + "-warn"));
    // the records as the system keeps them: errors and the default type on disk
    std::string found;
    // asked again until the system has them, with a hang net (ten times
    // 500 ms before)
    const auto net = std::chrono::steady_clock::now() + test_wait::hang_net();
    while (found.find(token + "-warn") == std::string::npos && std::chrono::steady_clock::now() < net) {
        std::this_thread::sleep_for(500ms);
        io::command show("/usr/bin/log", "show", "--last", "2m", "--style", "compact", "--predicate",
                         string("subsystem == \"com.sgcl.tests\" AND eventMessage CONTAINS \"" + token + "\""));
        auto out = show.output();
        if (out) {
            found = std::string(out->as_string_view());
        }
    }
    EXPECT_NE(found.find("[com.sgcl.tests:slog] " + token + " code=7 where=\"a b\""), std::string::npos) << found;
    EXPECT_NE(found.find(" E  "), std::string::npos) << found;   // the error type
    EXPECT_NE(found.find(token + "-warn"), std::string::npos) << found;
}

TEST(SlogOsLog_Tests, ACopySharesTheLog) {
    slog::os_log_handler h("com.sgcl.tests");
    slog::os_log_handler copy = h;
    EXPECT_EQ(copy.category(), "default");
    slog::logger log(copy, slog::level::debug);
    log.debug("debug records are kept only in memory: no failure either way");
    log.info("info likewise");
}
#endif
