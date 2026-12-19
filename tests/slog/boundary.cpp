//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// slog at its boundaries (DESIGN 408): every handle moved from and assigned
// to itself, a logger of an empty writer and of an empty handler, a
// handler, a writer and a value of the program that throw, an empty or a
// null message and key, values of a megabyte and lines at the size of a
// batch, the extreme levels, sampling at its limits, groups nested past
// the depth the module follows a value of the program to, the default
// records: record, attrs, value, message. What the formats write is
// compared with Go in oracle.cpp; the rest of the behaviour is in
// logger.cpp.
#include <tests/slog/common.h>
#include <tests/common/linearity.h>
#include <tests/common/eventually.h>
#include <sgcl/encoding.h>

#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <thread>
#include <tuple>
#include <type_traits>
#include <utility>
#include <unistd.h>

using namespace std::chrono_literals;
using slog_test::text_of;

namespace {
    constexpr int64_t At = 1790604301123456789;   // 2026-09-28T14:05:01.123456789Z

    // A writer that counts its writes and keeps what they wrote
    struct Counting {
    public:
        using families = sgcl::families<io::family::writer>;

        std::atomic<int> writes{0};
        std::string bytes;

        expected<size_t, io::error> write(span<const byte> d) {
            bytes.append(reinterpret_cast<const char*>(d.data()), d.size());
            ++writes;
            return d.size();
        }
    };

    // A writer of the program whose first `fail` writes throw
    struct Throwing {
    public:
        using families = sgcl::families<io::family::writer>;

        int fail = 1;
        std::string bytes;

        expected<size_t, io::error> write(span<const byte> d) {
            if (fail > 0) {
                --fail;
                throw std::runtime_error("the writer threw");
            }
            bytes.append(reinterpret_cast<const char*>(d.data()), d.size());
            return d.size();
        }
    };

    // What file descriptor 2 gets while f runs, through a pipe
    template<class F>
    std::string stderr_of(F&& f) {
        int pipe_fd[2];
        EXPECT_EQ(::pipe(pipe_fd), 0);
        const int saved = ::dup(2);
        ::dup2(pipe_fd[1], 2);
        f();
        ::dup2(saved, 2);
        ::close(saved);
        ::close(pipe_fd[1]);
        std::string out;
        char buf[4096];
        ssize_t n;
        while ((n = ::read(pipe_fd[0], buf, sizeof buf)) > 0) {
            out.append(buf, size_t(n));
        }
        ::close(pipe_fd[0]);
        return out;
    }

    size_t lines_in(const std::string& s) {
        size_t n = 0;
        for (char c : s) {
            n += c == '\n';
        }
        return n;
    }

    std::string str(const string_slice& s) {
        return std::string(s.data(), s.size());
    }

    std::string str(const string& s) {
        return std::string(s.data(), s.size());
    }

    std::string str(std::string_view s) {   // a record's message, a message's text (string_view, DESIGN 702)
        return std::string(s);
    }

    // The part of a line after " msg=", without the new line
    std::string after_msg(const std::string& line) {
        auto at = line.find(" msg=");
        auto end = line.find('\n', at);
        return at == std::string::npos ? line : line.substr(at + 5, end - at - 5);
    }

    // The part of a JSON line after "msg":, without the new line
    std::string after_json_msg(const std::string& line) {
        auto at = line.find(",\"msg\":");
        auto end = line.find('\n', at);
        return at == std::string::npos ? line : line.substr(at + 7, end - at - 7);
    }

    // Groups nested N + 1 deep, the innermost holding v=1: each level a
    // member of the next, so that each group refers to a live one
    template<int N>
    struct Nest {
        Nest<N - 1> inner;
        slog::group<decltype(inner.g)> g{"g", inner.g};
    };

    template<>
    struct Nest<0> {
        int v = 1;
        slog::group<char[2], int> g{"g", "v", v};
    };

    std::string repeated(const std::string& s, int n) {
        std::string out;
        for (int i = 0; i < n; ++i) {
            out += s;
        }
        return out;
    }

    // The key path of nested groups named g, down a kept record: the depth
    // reached, and the int found at the bottom (-1 for none)
    void walk(const slog::value& v, int& depth, int64_t& bottom) {
        for (auto a : v.as_group()) {
            if (a.value().type() == slog::value::kind::group) {
                ++depth;
                walk(a.value(), depth, bottom);
            } else if (a.value().type() == slog::value::kind::int64) {
                bottom = a.value().as_int();
            }
        }
    }

    // A described type whose pointer leads back to itself
    struct Node {
        int v = 1;
        tracked_ptr<Node> next;

        void describe(field_list& f) {
            f.add("v", v);
            f.add("next", next);
        }
    };
}

//--------------------------------------------------------------------
// logger
//--------------------------------------------------------------------
TEST(SlogBoundary_Tests, ALoggerMovedFromIsTheSameLogger) {
    // a move copies the word, as a move of a tracked_ptr does: the logger
    // moved from shares the output and the attributes still
    io::buffer out;
    auto a = slog::logger(out).with("k", 1);
    auto b = std::move(a);
    a.info("from a");
    b.info("from b");
    auto text = text_of(out);
    EXPECT_NE(text.find("msg=\"from a\" k=1\n"), std::string::npos) << text;
    EXPECT_NE(text.find("msg=\"from b\" k=1\n"), std::string::npos) << text;
    EXPECT_TRUE(a.enabled(slog::level::info));
    EXPECT_EQ(a.dropped(), 0u);
    a.flush();
    a.group("g").with("x", 2).info("child");
    EXPECT_NE(text_of(out).find("msg=child k=1 g.x=2\n"), std::string::npos);
    // assigned to itself, by copy and by move
    auto& same = b;
    b = same;
    b = std::move(same);
    out.clear();
    b.info("self");
    EXPECT_EQ(after_msg(text_of(out)), "self k=1");
}

TEST(SlogBoundary_Tests, ALoggerOfAnEmptyWriterCountsItsRecordsAsLost) {
    // An empty io::writer is no output: the record is lost, counted by
    // dropped() and said once on stderr, as a failed write is
    std::string err = stderr_of([] {
        slog::logger lg{io::writer()};
        lg.info("to nothing");
        lg.warn("again");
        EXPECT_EQ(lg.dropped(), 2u);
        auto json = slog::logger(slog::options{.out = io::writer(), .json = true});
        json.error("to nothing");
        EXPECT_EQ(json.dropped(), 1u);
        auto batched = slog::logger(slog::options{.out = io::writer(), .buffered = true});
        batched.info("a");
        batched.info("b");
        batched.flush();
        EXPECT_EQ(batched.dropped(), 2u);
    });
    EXPECT_EQ(lines_in(err), 3u) << err;   // once per output
    EXPECT_NE(err.find("sgcl::slog: a write failed: "), std::string::npos) << err;
}

TEST(SlogBoundary_Tests, ALoggerOfAnEmptyHandlerWritesTextOnStderr) {
    // constructor (4) with no handler: as options with no handler, the
    // lines go to options::out, io::stderr
    std::string err = stderr_of([] {
        slog::logger lg{slog::handler()};
        EXPECT_TRUE(lg.enabled(slog::level::info));
        EXPECT_FALSE(lg.enabled(slog::level::debug));
        lg.info("on stderr", "k", 1);
        EXPECT_EQ(lg.dropped(), 0u);
    });
    EXPECT_EQ(after_msg(err), "\"on stderr\" k=1") << err;
}

TEST(SlogBoundary_Tests, ADefaultConstructedLoggerWritesTextOnStderr) {
    // constructor (1): text lines on io::stderr from info up; every method
    // works, and a logger moved from it is the same logger (package 1274)
    std::string err = stderr_of([] {
        slog::logger lg;
        EXPECT_TRUE(lg.enabled(slog::level::info));
        EXPECT_FALSE(lg.enabled(slog::level::debug));
        lg.debug("below the level");
        lg.info("first", "k", 1);
        lg.warn("second");
        lg.error("third");
        lg.log(slog::level::info, "fourth");
        lg.with("a", 2).group("g").info("child", "x", 3);
        slog::logger moved(std::move(lg));
        lg.info("from the moved-from");
        moved.info("from the moved-to");
        lg.flush();
        EXPECT_EQ(lg.dropped(), 0u);
        EXPECT_EQ(moved.dropped(), 0u);
    });
    EXPECT_EQ(lines_in(err), 7u) << err;
    EXPECT_NE(err.find(" level=INFO msg=first k=1\n"), std::string::npos) << err;
    EXPECT_NE(err.find(" level=WARN msg=second\n"), std::string::npos) << err;
    EXPECT_NE(err.find(" level=ERROR msg=third\n"), std::string::npos) << err;
    EXPECT_NE(err.find(" msg=fourth\n"), std::string::npos) << err;
    EXPECT_NE(err.find(" msg=child a=2 g.x=3\n"), std::string::npos) << err;
    EXPECT_NE(err.find(" msg=\"from the moved-from\"\n"), std::string::npos) << err;
    EXPECT_NE(err.find(" msg=\"from the moved-to\"\n"), std::string::npos) << err;
    EXPECT_EQ(err.find("below the level"), std::string::npos) << err;
}

TEST(SlogBoundary_Tests, AHandlerThatThrows) {
    struct Throws {
        using families = sgcl::families<slog::family::handler>;   // DESIGN 783: a handler of the program's declares the family
        int* calls;
        bool* refuse;

        void handle(const slog::record& r) const {
            ++*calls;
            if (str(r.message()) == "throw") {
                throw std::runtime_error("the handler threw");
            }
        }

        bool enabled(slog::level) const {
            if (*refuse) {
                throw std::runtime_error("enabled threw");
            }
            return true;
        }
    };
    int calls = 0;
    bool refuse = false;
    auto lg = slog::logger(Throws{&calls, &refuse});
    EXPECT_THROW(lg.info("throw", "k", 1), std::runtime_error);
    lg.info("next");   // the logger goes on
    EXPECT_EQ(calls, 2);
    refuse = true;
    EXPECT_THROW((void)lg.enabled(slog::level::info), std::runtime_error);
    EXPECT_THROW(lg.info("asked first"), std::runtime_error);
    EXPECT_EQ(calls, 2);   // the record was not made
    refuse = false;
    lg.with("a", 1).group("g").info("after");
    EXPECT_EQ(calls, 3);
}

TEST(SlogBoundary_Tests, AValueThatThrowsLeavesTheLoggerAsItWas) {
    struct BadText {
        string to_text() const {
            throw std::runtime_error("to_text threw");
        }
    };
    struct BadFormat {
        int n = 0;
    };
    io::buffer out;
    auto lg = slog::logger(slog::options{.out = out, .utc = true});
    EXPECT_THROW(lg.info("m", "k", BadText()), std::runtime_error);
    EXPECT_THROW((void)lg.with("k", BadText()), std::runtime_error);
    lg.info("after", "k", 1);   // the thread's line is free again, nothing of the failed record in it
    EXPECT_EQ(lines_in(text_of(out)), 1u);
    EXPECT_EQ(after_msg(text_of(out)), "after k=1");
}

TEST(SlogBoundary_Tests, AWriterThatThrows) {
    // unbuffered: the exception comes out of the verb, the next record is
    // written
    sgcl::tracked_ptr<Throwing> w = make_tracked<Throwing>();
    auto lg = slog::logger(w);
    EXPECT_THROW(lg.info("lost"), std::runtime_error);
    lg.info("written");
    EXPECT_EQ(lines_in(w->bytes), 1u);
    EXPECT_EQ(after_msg(w->bytes), "written");
    // buffered: out of the warn that writes the batch, and of flush(); the
    // batch is usable after either (its lock let go), the throwing write's
    // lines lost
    sgcl::tracked_ptr<Throwing> b = make_tracked<Throwing>();
    auto batched = slog::logger(slog::options{.out = b, .buffered = true});
    batched.info("one");
    EXPECT_THROW(batched.warn("two"), std::runtime_error);
    std::atomic<bool> done{false};
    std::thread t([&] {
        batched.info("three");
        b->fail = 1;
        try {
            batched.flush();
        } catch (const std::runtime_error&) {
            done = true;
        }
        batched.info("four");
        batched.flush();
    });
    (void)test_wait::eventually([&] { return done.load(); });   // a hang net: a slot left locked hangs the thread
    ASSERT_TRUE(done.load()) << "the batch stayed locked after the writer threw";
    t.join();
    EXPECT_EQ(after_msg(b->bytes), "four");
    EXPECT_EQ(lines_in(b->bytes), 1u);
    // a worker's batch written on its way to sleep, where nobody takes the
    // exception: its lines counted as lost
    sgcl::tracked_ptr<Throwing> idle = make_tracked<Throwing>();
    auto by_worker = slog::logger(slog::options{.out = idle, .buffered = true});
    async::spawn([by_worker]() -> async::task<> {
        by_worker.info("one");
        by_worker.info("two");
        co_return;
    }).wait();
    (void)test_wait::eventually([&] { return by_worker.dropped() != 0; });
    EXPECT_EQ(by_worker.dropped(), 2u);
    by_worker.info("three");
    by_worker.flush();
    EXPECT_EQ(after_msg(idle->bytes), "three");
}

TEST(SlogBoundary_Tests, AnEmptyOrNullMessageAndKey) {
    slog_test::FixedTime at(At);
    const char* none = nullptr;
    auto [text, json] = slog_test::both([&](const slog::logger& l) {
        l.info(none, none, 1, "", 2);
        l.info("", "k", "");
        l.with(none, 3).group(none).group("").info(std::string());
    });
    EXPECT_EQ(text,
              "time=2026-09-28T14:05:01.123Z level=INFO msg=\"\" \"\"=1 \"\"=2\n"
              "time=2026-09-28T14:05:01.123Z level=INFO msg=\"\" k=\"\"\n"
              "time=2026-09-28T14:05:01.123Z level=INFO msg=\"\" \"\"=3\n");
    EXPECT_EQ(json,
              "{\"time\":\"2026-09-28T14:05:01.123456789Z\",\"level\":\"INFO\",\"msg\":\"\",\"\":1,\"\":2}\n"
              "{\"time\":\"2026-09-28T14:05:01.123456789Z\",\"level\":\"INFO\",\"msg\":\"\",\"k\":\"\"}\n"
              "{\"time\":\"2026-09-28T14:05:01.123456789Z\",\"level\":\"INFO\",\"msg\":\"\",\"\":3}\n");
    // a handler sees them empty
    slog::memory kept;
    slog::logger(kept).info(none, none, 1);
    auto r = kept.records()[0];
    EXPECT_TRUE(r.message().empty());
    // the text of a record, an attribute's key and a group's name are views
    // (DESIGN 702, 828): the record lies in the caller's frame, no owner
    static_assert(std::is_same_v<decltype(r.message()), sgcl::string_view>);
    static_assert(std::is_same_v<decltype((*r.begin()).key()), sgcl::string_view>);
    static_assert(std::is_same_v<decltype(std::declval<const slog::attr_path&>()[0]), sgcl::string_view>);
    static_assert(std::is_same_v<decltype(std::declval<const slog::message&>().text()), sgcl::string_view>);
    ASSERT_EQ(r.size(), 1u);
    EXPECT_TRUE((*r.begin()).key().empty());
    EXPECT_EQ((*r.begin()).value().as_int(), 1);
}

TEST(SlogBoundary_Tests, ValuesOfAMegabyte) {
    slog_test::FixedTime at(At);
    const std::string plain(1 << 20, 'x');
    const std::string lines(1 << 20, '\n');   // each byte escaped as two
    sgcl::tracked_ptr<Counting> w = make_tracked<Counting>();
    auto lg = slog::logger(slog::options{.out = w, .utc = true});
    lg.info("m", "v", plain);
    lg.info("m", "v", lines);
    lg.info(plain);
    lg.info("m", plain.c_str(), 1);
    lg.info("small");   // the line grown to the largest record still makes a small one
    EXPECT_EQ(w->writes.load(), 5);
    const std::string head = "time=2026-09-28T14:05:01.123Z level=INFO msg=";
    const std::string expect = head + "m v=" + plain + "\n" + head + "m v=\"" + repeated("\\n", 1 << 20) + "\"\n" + head + plain + "\n" + head
                             + "m " + plain + "=1\n" + head + "small\n";
    EXPECT_TRUE(w->bytes == expect);
    // JSON: a control byte as \u00XX, six bytes each
    sgcl::tracked_ptr<Counting> j = make_tracked<Counting>();
    const std::string controls(1 << 20, '\x01');
    slog::logger(slog::options{.out = j, .json = true, .utc = true}).info("m", "v", controls);
    EXPECT_EQ(j->bytes.size(), after_json_msg(j->bytes).size() + std::string("{\"time\":\"2026-09-28T14:05:01.123456789Z\",\"level\":\"INFO\",\"msg\":").size() + 1);
    EXPECT_EQ(after_json_msg(j->bytes), "\"m\",\"v\":\"" + repeated("\\u0001", 1 << 20) + "\"}");
    // kept by with() and by a clone, the copies whole
    io::buffer out;
    slog::logger(slog::options{.out = out, .utc = true}).with("v", plain).info("m");
    EXPECT_TRUE(after_msg(text_of(out)) == "m v=" + plain);
    slog::memory kept;
    slog::logger(kept).info("m", "v", plain);
    EXPECT_TRUE(str((*kept.records()[0].begin()).value().as_string()) == plain);
}

TEST(SlogBoundary_Tests, LinesAtTheSizeOfABatch) {
    slog_test::FixedTime at(At);
    constexpr size_t Batch = 32 * 1024;
    sgcl::tracked_ptr<Counting> w = make_tracked<Counting>();
    auto lg = slog::logger(slog::options{.out = w, .utc = true, .buffered = true});
    // the length of a line around a value of n bytes
    lg.info("m", "v", "a");
    lg.flush();
    const size_t around = w->bytes.size() - 1;
    w->bytes.clear();
    w->writes = 0;
    // a line of exactly a batch waits in it
    lg.info("m", "v", std::string(Batch - around, 'x'));
    EXPECT_EQ(w->writes.load(), 0);
    lg.flush();
    EXPECT_EQ(w->writes.load(), 1);
    EXPECT_EQ(w->bytes.size(), Batch);
    // a byte more is written alone, at once
    lg.info("m", "v", std::string(Batch - around + 1, 'x'));
    EXPECT_EQ(w->writes.load(), 2);
    EXPECT_EQ(w->bytes.size(), 2 * Batch + 1);
    // a line that fills the rest of a batch exactly, then one byte more
    lg.info("m", "v", std::string(100, 'x'));
    lg.info("m", "v", std::string(Batch - 2 * around - 100, 'x'));
    EXPECT_EQ(w->writes.load(), 2);
    lg.info("m", "v", "a");   // does not fit: the full batch first
    EXPECT_EQ(w->writes.load(), 3);
    lg.flush();
    EXPECT_EQ(w->writes.load(), 4);
    EXPECT_EQ(w->bytes.size(), 3 * Batch + 1 + around + 1);
    EXPECT_EQ(lines_in(w->bytes), 5u);
}

TEST(SlogBoundary_Tests, TheExtremeLevels) {
    slog_test::FixedTime at(At);
    io::buffer out;
    auto all = slog::logger(slog::options{.out = out, .level = slog::level(INT8_MIN), .utc = true});
    all.log(slog::level(INT8_MIN), "m");
    all.log(slog::level(INT8_MAX), "m");
    auto text = text_of(out);
    EXPECT_NE(text.find("level=DEBUG-124 msg=m\n"), std::string::npos) << text;   // Go's Level.String
    EXPECT_NE(text.find("level=ERROR+119 msg=m\n"), std::string::npos) << text;
    out.clear();
    slog::logger(slog::options{.out = out, .level = slog::level(INT8_MIN), .json = true, .utc = true}).log(slog::level(INT8_MAX), "m");
    EXPECT_NE(text_of(out).find("\"level\":\"ERROR+119\""), std::string::npos);
    auto top = slog::logger(out, slog::level(INT8_MAX));
    EXPECT_FALSE(top.enabled(slog::level::error));
    EXPECT_TRUE(top.enabled(slog::level(INT8_MAX)));
    slog::level_var v(slog::level(INT8_MIN));
    auto by_var = slog::logger(slog::options{.out = out, .level_var = v});
    EXPECT_TRUE(by_var.enabled(slog::level(INT8_MIN)));
    v.set(slog::level(INT8_MAX));
    EXPECT_EQ(v.get(), slog::level(INT8_MAX));
    EXPECT_FALSE(by_var.enabled(slog::level(INT8_MAX - 1)));
    EXPECT_TRUE(by_var.enabled(slog::level(INT8_MAX)));
    // a level_var moved from is the same variable
    auto moved = std::move(v);
    v.set(slog::level::warn);
    EXPECT_EQ(moved.get(), slog::level::warn);
    auto& same = v;
    v = same;
    EXPECT_EQ(v.get(), slog::level::warn);
}

TEST(SlogBoundary_Tests, SamplingAtItsLimits) {
    slog_test::FixedTime at(At);
    io::buffer out;
    // a span of zero or below is no sampling
    auto none = slog::logger(slog::options{.out = out, .sample_first = 0, .sample_per = -1s});
    for (int i = 0; i < 3; ++i) {
        none.info("same");
    }
    EXPECT_EQ(lines_in(text_of(out)), 3u);
    out.clear();
    // none first, none then: every record left out, and said in the next span
    auto quiet = slog::logger(slog::options{.out = out, .utc = true, .sample_per = 1s});
    for (int i = 0; i < 4; ++i) {
        quiet.info("same");
    }
    EXPECT_EQ(lines_in(text_of(out)), 0u);
    at.clock.advance(1s);
    quiet.info("other");
    EXPECT_EQ(text_of(out), "time=2026-09-28T14:05:02.123Z level=WARN msg=\"records sampled out\" count=4\n");
    out.clear();
    // every one: first 0, then 1
    auto every = slog::logger(slog::options{.out = out, .sample_then = 1, .sample_per = 1s});
    for (int i = 0; i < 5; ++i) {
        every.info("same");
    }
    EXPECT_EQ(lines_in(text_of(out)), 5u);
    out.clear();
    // the largest first
    auto most = slog::logger(slog::options{.out = out, .sample_first = UINT32_MAX, .sample_per = sgcl::duration::max()});
    for (int i = 0; i < 5; ++i) {
        most.info("same");
    }
    EXPECT_EQ(lines_in(text_of(out)), 5u);
}

//--------------------------------------------------------------------
// groups at the depth limit
//--------------------------------------------------------------------
TEST(SlogBoundary_Tests, GroupsNestedPastSixtyFourLevels) {
    // groups of the program are its own, finite: every level is written,
    // in both formats, and kept whole by with() and by a clone; the depth
    // the module stops at (64) is for a value of the program that points
    // back to itself
    slog_test::FixedTime at(At);
    Nest<69> deep;   // 70 groups
    auto [text, json] = slog_test::both([&](const slog::logger& l) {
        l.info("m", deep.g);
        l.with(deep.g).info("m");
    });
    const std::string line_text = "m " + repeated("g.", 70) + "v=1";
    const std::string line_json = "\"m\"," + repeated("\"g\":{", 70) + "\"v\":1" + repeated("}", 70) + "}";
    EXPECT_EQ(lines_in(text), 2u);
    EXPECT_EQ(after_msg(text.substr(0, text.find('\n') + 1)), line_text);
    EXPECT_EQ(after_msg(text.substr(text.find('\n') + 1)), line_text);
    EXPECT_EQ(after_json_msg(json.substr(0, json.find('\n') + 1)), line_json);
    EXPECT_EQ(after_json_msg(json.substr(json.find('\n') + 1)), line_json);
    slog::memory kept;
    slog::logger(kept).info("m", deep.g);
    int depth = 1;
    int64_t bottom = -1;
    walk((*kept.records()[0].begin()).value(), depth, bottom);
    EXPECT_EQ(depth, 70);
    EXPECT_EQ(bottom, 1);
}

TEST(SlogBoundary_Tests, ALoggerInSeventyGroups) {
    io::buffer out;
    slog::memory kept;
    auto lg = slog::logger(slog::options{.out = out, .json = true});
    auto to_kept = slog::logger(kept);
    for (int i = 0; i < 70; ++i) {
        lg = lg.group("g");
        to_kept = to_kept.group("g");
    }
    lg.info("m", "v", 1);
    EXPECT_EQ(after_json_msg(text_of(out)), "\"m\"," + repeated("\"g\":{", 70) + "\"v\":1" + repeated("}", 70) + "}");
    to_kept.info("m", "v", 1);
    int depth = 1;
    int64_t bottom = -1;
    walk((*kept.records()[0].begin()).value(), depth, bottom);
    EXPECT_EQ(depth, 70);
    EXPECT_EQ(bottom, 1);
}

TEST(SlogBoundary_Tests, AValueThatPointsBackToItself) {
    // the pointer back to the value on the way is a cycle (audit io-rest 2):
    // "..." in text, json.Marshal's cycle error in JSON, by with() and by a
    // clone alike; before, it was followed 64 levels deep
    slog_test::FixedTime at(At);
    tracked_ptr<Node> node = make_tracked<Node>();
    node->next = node;
    auto [text, json] = slog_test::both([&](const slog::logger& l) {
        l.info("m", "n", *node);
        l.with("n", *node).info("m");
    });
    const std::string first_text = text.substr(0, text.find('\n') + 1);
    EXPECT_EQ(first_text, text.substr(text.find('\n') + 1));
    const std::string first_json = json.substr(0, json.find('\n') + 1);
    EXPECT_EQ(first_json, json.substr(json.find('\n') + 1));
    EXPECT_TRUE(first_text.ends_with(" msg=m n.v=1 n.next=...\n")) << first_text;
    EXPECT_TRUE(first_json.ends_with(",\"n\":{\"v\":1,\"next\":\"!ERROR:json: unsupported value: encountered a cycle\"}}\n")) << first_json;
    auto parsed = encoding::json::parse(string(first_json));
    EXPECT_TRUE(parsed.has_value());
    // a clone: the cycle kept as a value of both texts
    slog::memory kept;
    slog::logger(kept).info("m", "n", *node);
    int depth = 1;
    int64_t bottom = -1;
    walk((*kept.records()[0].begin()).value(), depth, bottom);
    EXPECT_EQ(depth, 1);
    EXPECT_EQ(bottom, 1);
    const slog::value n = (*kept.records()[0].begin()).value();
    EXPECT_EQ(std::string(n.text().as_string_view()), "[v=1 next=...]");
    EXPECT_EQ(std::string(n.json().as_string_view()), "{\"v\":1,\"next\":\"!ERROR:json: unsupported value: encountered a cycle\"}");
    node->next = nullptr;   // the cycle let go of
}

namespace {
    // A node of a list linked both ways: two ways back at every level
    struct Linked {
        int id = 0;
        tracked_ptr<Linked> prev;
        tracked_ptr<Linked> next;

        void describe(field_list& f) {
            f.add("id", id);
            f.add("prev", prev);
            f.add("next", next);
        }
    };

    // A node with its children in a container (KindAny) and its parent
    struct Tree {
        int id = 0;
        vector<tracked_ptr<Tree>> children;
        tracked_ptr<Tree> parent;

        void describe(field_list& f) {
            f.add("id", id);
            f.add("children", children);
            f.add("parent", parent);
        }
    };
}

// Audit io-rest 2: two nodes linked both ways (prev and next) were followed
// along every path, 2^64 of them: the text and JSON handlers and the clone
// never returned. Each call now well under a second, the cycles written
TEST(SlogBoundary_Tests, NodesLinkedBothWays) {
    slog_test::FixedTime at(At);
    tracked_ptr<Linked> a = make_tracked<Linked>();
    tracked_ptr<Linked> b = make_tracked<Linked>();
    a->id = 1;
    b->id = 2;
    a->next = b;
    a->prev = b;
    b->prev = a;
    b->next = a;
    // quickly: the work of each call bounded, not its wall-clock time (a
    // second of it before, which a loaded machine stretches); a call that
    // follows the 2^64 paths never ends, one that writes each node once is
    // microseconds, the bound 50 ms of nominal work (instructions / 8e9)
    const double bound = 0.05 * sanitizer::work_factor;
    auto [text, json] = slog_test::both([&](const slog::logger& l) {
        l.info("m", "node", *a);
    });
    EXPECT_LT(linearity::work_of([&] { (void)slog_test::both([&](const slog::logger& l) { l.info("m", "node", *a); }); }), bound);
    EXPECT_TRUE(text.ends_with(" msg=m node.id=1 node.prev.id=2 node.prev.prev=... node.prev.next=... node.next.id=2 node.next.prev=... node.next.next=...\n")) << text;
    static constexpr std::string_view Cycle = "\"!ERROR:json: unsupported value: encountered a cycle\"";
    const std::string inner = "{\"id\":2,\"prev\":" + std::string(Cycle) + ",\"next\":" + std::string(Cycle) + "}";
    EXPECT_TRUE(json.ends_with(",\"node\":{\"id\":1,\"prev\":" + inner + ",\"next\":" + inner + "}}\n")) << json;
    // a clone (slog::memory) and with(): the same, as quickly
    slog::memory kept;
    slog::logger(kept).info("m", "node", *b);
    slog::logger(kept).with("node", *a).info("w");
    EXPECT_LT(linearity::work_of([&] {
        slog::memory again;
        slog::logger(again).info("m", "node", *b);
        slog::logger(again).with("node", *a).info("w");
    }), bound);
    for (const auto& r : kept.records()) {
        const slog::value v = (*r.begin()).value();
        const bool clone = std::string_view(r.message().data(), r.message().size()) == "m";   // the clone of b, else the with() of a
        const std::string other = clone ? "1" : "2";
        const std::string own = clone ? "2" : "1";
        const std::string twice = "[id=" + other + " prev=... next=...]";
        EXPECT_EQ(std::string(v.text().as_string_view()), "[id=" + own + " prev=" + twice + " next=" + twice + "]");
        const std::string inner_kept = "{\"id\":" + other + ",\"prev\":" + std::string(Cycle) + ",\"next\":" + std::string(Cycle) + "}";
        EXPECT_EQ(std::string(v.json().as_string_view()), "{\"id\":" + own + ",\"prev\":" + inner_kept + ",\"next\":" + inner_kept + "}");
    }
    // a longer list: linear in its nodes, each written once with its two cycles
    tracked_ptr<Linked> head = make_tracked<Linked>();
    tracked_ptr<Linked> tail = head;
    for (int i = 1; i < 40; ++i) {
        tracked_ptr<Linked> n = make_tracked<Linked>();
        n->id = i;
        n->prev = tail;
        tail->next = n;
        tail = n;
    }
    auto list = slog_test::both([&](const slog::logger& l) {
        l.info("m", "head", *head);
    });
    EXPECT_LT(linearity::work_of([&] { (void)slog_test::both([&](const slog::logger& l) { l.info("m", "head", *head); }); }), bound);
    size_t ids = 0;
    for (size_t at = 0; (at = list.first.find(".id=", at)) != std::string::npos; ++at) {
        ++ids;
    }
    EXPECT_EQ(ids, 40u);
    // a tree: children in a container, each with its parent
    tracked_ptr<Tree> root = make_tracked<Tree>();
    for (int i = 1; i <= 3; ++i) {
        tracked_ptr<Tree> c = make_tracked<Tree>();
        c->id = i;
        c->parent = root;
        root->children.push_back(c);
    }
    auto tree = slog_test::both([&](const slog::logger& l) {
        l.info("m", "root", *root);
    });
    EXPECT_LT(linearity::work_of([&] { (void)slog_test::both([&](const slog::logger& l) { l.info("m", "root", *root); }); }), bound);
    EXPECT_NE(tree.first.find("root.id=0"), std::string::npos) << tree.first;
    EXPECT_NE(tree.second.find("encountered a cycle"), std::string::npos) << tree.second;
    a->prev = nullptr;
    a->next = nullptr;
    b->prev = nullptr;
    b->next = nullptr;
    for (tracked_ptr<Linked> n = head; n; n = n->next) {
        n->prev = nullptr;
    }
    for (auto& c : root->children) {
        c->parent = nullptr;
    }
}

//--------------------------------------------------------------------
// a kept text past the 32 bits of its length
//--------------------------------------------------------------------
// The text form of a value of the program that with() and clone() keep has
// its length in 32 bits: a longer one is cut to fit, at the start of a
// code point, rather than its length wrapped (the cut itself, at any
// limit)
TEST(SlogBoundary_Tests, AKeptTextIsCutAtTheStartOfACodePoint) {
    using slog::detail::cut_text;
    EXPECT_EQ(cut_text("abc", 3, 3), 3u);
    EXPECT_EQ(cut_text("abc", 3, 10), 3u);
    EXPECT_EQ(cut_text("abcd", 4, 3), 3u);
    EXPECT_EQ(cut_text("abc", 3, 0), 0u);
    EXPECT_EQ(cut_text("", 0, 0), 0u);
    EXPECT_EQ(cut_text("a\xc3\xa9", 3, 2), 1u);              // é cut in two: back before it
    EXPECT_EQ(cut_text("a\xc3\xa9" "b", 4, 3), 3u);             // é whole
    EXPECT_EQ(cut_text("a\xf0\x9f\x98\x80" "b", 6, 3), 1u);   // a four-byte code point cut at any byte
    EXPECT_EQ(cut_text("a\xf0\x9f\x98\x80" "b", 6, 4), 1u);
    EXPECT_EQ(cut_text("a\xf0\x9f\x98\x80" "b", 6, 5), 5u);
    EXPECT_EQ(cut_text("\x80\x80\x80\x80\x80\x80", 6, 5), 2u);   // ill-formed: three bytes back at most
}

namespace {
    // A container whose %+v text passes 4 GiB from little memory: the
    // pointers lead to one vector of NaNs (4 bytes of text each), and the
    // first NaN fails its JSON, which is then slog's short error string
    struct Wide {
        vector<tracked_ptr<vector<double>>> v;

        void describe(field_list& f) {
            f.add("v", v);
        }
    };
}

// The same through clone(), a text of 4.3 GiB: about 9 GB of memory for a
// few seconds, so not under a sanitizer nor on a machine under 16 GB
TEST(SlogBoundary_Tests, AKeptTextPastFourGiBIsCut) {
#if defined(__has_feature)
#if __has_feature(address_sanitizer) || __has_feature(thread_sanitizer)
    GTEST_SKIP() << "4 GiB of text under a sanitizer";
#endif
#endif
    if (sgcl::detail::os::physical_memory() < (size_t(16) << 30)) {
        GTEST_SKIP() << "under 16 GB of memory";
    }
    tracked_ptr<vector<double>> nans = make_tracked<vector<double>>(size_t(1) << 20, std::nan(""));
    Wide wide;
    for (int i = 0; i < 1100; ++i) {   // 1100 times 4 MiB of text
        wide.v.push_back(nans);
    }
    slog::memory kept;
    slog::logger(kept).info("m", "r", wide);
    wide.v.clear();
    auto r = kept.records()[0];
    auto group = (*r.begin()).value().as_group();
    ASSERT_EQ(group.size(), 1u);
    const auto v = *group.begin();
    EXPECT_EQ(v.value().type(), slog::value::kind::any);
    EXPECT_EQ(str(v.value().json()), "\"!ERROR:json: unsupported value: NaN\"");
    const slog::detail::Value& kept_value = slog::detail::Access::of(v)->value;
    EXPECT_EQ(kept_value.count, UINT32_MAX);   // the length wrapped to about 319 MB before
    const std::string_view text(kept_value.s.p + kept_value.s.n, kept_value.count);
    EXPECT_EQ(text.substr(0, 10), "[[NaN NaN ");
    EXPECT_EQ(text.substr(text.size() - 4).find_first_not_of("NaN "), std::string_view::npos);
}

//--------------------------------------------------------------------
// handler and memory
//--------------------------------------------------------------------

TEST(SlogBoundary_Tests, AnEmptyHandler) {
    slog::handler h;
    EXPECT_FALSE(bool(h));
    EXPECT_THROW(h.handle(slog::record()), std::logic_error);
    EXPECT_THROW((void)h.enabled(slog::level::info), std::logic_error);
    auto copy = h;
    EXPECT_FALSE(bool(copy));
}

namespace {
    struct CountingHandler {
        using families = sgcl::families<slog::family::handler>;   // DESIGN 783: a handler of the program's declares the family
        int* seen;

        void handle(const slog::record&) const {
            ++*seen;
        }
    };
}

// An empty handler, made by its default constructor or of a null
// tracked_ptr, throws the logic_error of every empty interface value at
// the call (DESIGN 781): on 63320a20d the message was another ("no handler
// is held"), and a handler of a null tracked_ptr was held (operator bool
// true) and ended the process with SIGSEGV at its first record
TEST(SlogBoundary_Tests, AnEmptyHandlerThrowsTheLogicErrorOfAnEmptyValue) {
    const std::string message = "sgcl::slog::handler: an operation on an empty value (default-constructed)";
    tracked_ptr<CountingHandler> null;
    for (const slog::handler& h : {slog::handler(), slog::handler(null)}) {
        EXPECT_FALSE(bool(h));
        try {
            h.handle(slog::record());
            ADD_FAILURE() << "handle of an empty handler threw nothing";
        } catch (const std::logic_error& e) {
            EXPECT_EQ(e.what(), message);
        }
        try {
            (void)h.enabled(slog::level::info);
            ADD_FAILURE() << "enabled of an empty handler threw nothing";
        } catch (const std::logic_error& e) {
            EXPECT_EQ(e.what(), message);
        }
    }
    static_assert(std::is_nothrow_default_constructible_v<slog::handler> && std::is_nothrow_copy_constructible_v<slog::handler>);
    static_assert(std::is_nothrow_constructible_v<slog::handler, const tracked_ptr<CountingHandler>&>);
    static_assert(noexcept(bool(std::declval<const slog::handler&>())));
    // a handler given later takes records
    int seen = 0;
    slog::handler later;
    later = slog::handler(tracked_ptr<CountingHandler>(make_tracked<CountingHandler>(CountingHandler{&seen})));
    later.handle(slog::record());
    EXPECT_EQ(seen, 1);
}

// Handlers compare by their object (MIXINS 8): two of one object equal,
// of two objects not, two empty ones equal; a temporary is copied into an
// object of its own
TEST(SlogBoundary_Tests, HandlersCompareByTheirObject) {
    int seen = 0;
    tracked_ptr<CountingHandler> p(make_tracked<CountingHandler>(CountingHandler{&seen}));
    tracked_ptr<CountingHandler> q(make_tracked<CountingHandler>(CountingHandler{&seen}));
    slog::handler a(p);
    slog::handler b(p);
    slog::handler c(q);
    slog::handler copy = a;
    EXPECT_TRUE(a == b);
    EXPECT_TRUE(a == copy);
    EXPECT_FALSE(a == c);
    EXPECT_TRUE(a != c);
    // an lvalue of a plain object does not bind (DESIGN 783): make_tracked
    // and the tracked_ptr, or a temporary
    static_assert(!std::is_constructible_v<slog::handler, CountingHandler&>);
    static_assert(!std::is_constructible_v<slog::handler, const CountingHandler&>);
    EXPECT_FALSE(slog::handler(CountingHandler{&seen}) == slog::handler(CountingHandler{&seen}));
    EXPECT_TRUE(slog::handler() == slog::handler());
    EXPECT_TRUE(slog::handler() == slog::handler(tracked_ptr<CountingHandler>()));
    EXPECT_FALSE(a == slog::handler());
    EXPECT_TRUE(slog::handler() != a);
    static_assert(noexcept(a == b) && noexcept(a != b));
}

TEST(SlogBoundary_Tests, AHandlerAndAMemoryMovedFromAreTheSame) {
    slog::memory kept;
    slog::handler h(kept);
    auto moved = std::move(h);
    EXPECT_TRUE(bool(h));
    h.handle(slog::record());
    moved.handle(slog::record());
    EXPECT_EQ(kept.size(), 2u);
    auto& same = h;
    h = same;
    h = std::move(same);
    EXPECT_TRUE(h.enabled(slog::level(INT8_MIN)));
    auto other = std::move(kept);
    kept.clear();
    EXPECT_EQ(other.size(), 0u);
    auto& itself = kept;
    kept = itself;
    kept.clear();   // twice, of nothing
    EXPECT_TRUE(kept.records().empty());
}

namespace {
    // A handler handle of the test's own (white-box: io::detail::ValueHandle
    // is the library's hook, DESIGN 783), whose state may be absent: the one way to an empty
    // handle of a handler, since every handle of slog makes its state in
    // its constructor and a copy or a move shares it
    struct EmptyableState {
        int* seen;

        void handle(const slog::record&) const {
            ++*seen;
        }
    };

    class EmptyableHandle {
    public:
        using families = sgcl::families<slog::family::handler>;   // DESIGN 783: a handler of the program's declares the family
        EmptyableHandle() noexcept = default;

        explicit EmptyableHandle(int* seen)
        : _s(make_tracked<EmptyableState>(EmptyableState{seen})) {
        }

        void handle(const slog::record& r) const {
            _s->handle(r);
        }

    private:
        friend struct slog::detail::HandlerAccess;

        const tracked_ptr<EmptyableState>& _handler_state() const noexcept {
            return _s;
        }

        tracked_ptr<EmptyableState> _s;
    };
}

namespace sgcl::io::detail {
    template<>
    struct ValueHandle<EmptyableHandle> : slog::detail::HandlerHandle<EmptyableHandle> {};
}

// A handler made of a handle of the library binds the handle's state, never
// the handle object (MIXINS 8, RULES 3.5): two handlers of one memory, of
// it and of its copy, of it as an lvalue and as a temporary, are the same
// object and take into the same records. On 63320a20d each was a copy of
// the handle in a managed object of its own: not equal
TEST(SlogBoundary_Tests, HandlersOfOneHandleAreTheSameObject) {
    slog::memory kept;
    slog::memory copy = kept;
    slog::handler a(kept);
    slog::handler b(kept);
    slog::handler c(copy);
    slog::handler d{slog::memory(kept)};
    EXPECT_TRUE(a == b);
    EXPECT_TRUE(a == c);
    EXPECT_TRUE(a == d);
    EXPECT_FALSE(a == slog::handler(slog::memory()));   // another memory, another state
    slog::record r;
    a.handle(r);
    b.handle(r);
    d.handle(r);
    EXPECT_EQ(kept.size(), 3u);
    EXPECT_EQ(copy.records().size(), 3u);
    // the other handles of slog that are handlers
    io::buffer out;
    slog::syslog s(io::writer(out), {.app_name = "a", .hostname = "h"});
    slog::syslog s2 = s;
    EXPECT_TRUE(slog::handler(s) == slog::handler(s2));
    EXPECT_FALSE(slog::handler(s) == a);
    slog::handler(s2).handle(r);
    EXPECT_EQ(s.dropped(), 0u);
    EXPECT_FALSE(out.text().empty());
    slog::os_log_handler o("com.sgcl.tests", "slog");
    slog::os_log_handler o2 = o;
    EXPECT_TRUE(slog::handler(o) == slog::handler(o2));
    EXPECT_EQ(slog::handler(o).enabled(slog::level::error), o.enabled(slog::level::error));
    static_assert(sizeof(slog::handler) == 3 * sizeof(void*));   // three words, as before
    // binding a handle copies a word and allocates nothing: it cannot throw
    static_assert(std::is_nothrow_constructible_v<slog::handler, const slog::memory&>);
    static_assert(std::is_nothrow_constructible_v<slog::handler, slog::memory&&>);
    static_assert(std::is_nothrow_constructible_v<slog::handler, const slog::syslog&>);
    static_assert(std::is_nothrow_constructible_v<slog::handler, slog::journald&&>);
    static_assert(std::is_nothrow_constructible_v<slog::handler, const slog::os_log_handler&>);
}

// The handle may go before the handler: the handler holds the state, the
// handle object is not referenced (a collection between the drop and the
// write); the records read through a second handle of the same state
TEST(SlogBoundary_Tests, AHandlerOutlivesTheHandleItWasMadeFrom) {
    slog::memory reader;
    slog::handler h;
    off_frame([&] {
        slog::memory first;
        reader = first;
        h = slog::handler(first);
    });
    collector::force_collect(true);
    h.handle(slog::record());
    EXPECT_EQ(reader.size(), 1u);
    off_frame([&] {
        h = slog::handler(slog::memory());   // a temporary handle: its state kept
    });
    collector::force_collect(true);
    h.handle(slog::record());
    EXPECT_TRUE(bool(h));
}

// A handler made of a syslog lvalue that goes with its frame: the handler
// holds the syslog's state, never the address of the handle object (RULES
// 3.5); the frame is overwritten, a collection runs, and the record still
// reaches the syslog's writer. On 867e96b6f the handler of an lvalue kept
// the handle object's stack address and read the overwritten word as the
// state
TEST(SlogBoundary_Tests, AHandlerOfASyslogLvalueOutlivesItsFrame) {
    io::buffer out;
    slog::handler h;
    off_frame([&] {
        slog::syslog s(io::writer(out), {.app_name = "kept", .hostname = "h"});
        h = slog::handler(s);
    });
    off_frame([] {
        volatile unsigned char junk[4096];
        for (auto& c : junk) {
            c = 0xA5;
        }
    });
    collector::force_collect(true);
    off_frame([&] {
        h.handle(slog::record());
    });
    EXPECT_NE(slog_test::text_of(out).find(" h kept "), std::string::npos);
}

// An empty handle makes an empty handler: operator bool false, == to the
// default one, the logic_error of an empty value at the call (DESIGN 781)
TEST(SlogBoundary_Tests, AnEmptyHandleMakesAnEmptyHandler) {
    EmptyableHandle empty;
    slog::handler h(empty);
    EXPECT_FALSE(bool(h));
    EXPECT_TRUE(h == slog::handler());
    EXPECT_THROW(h.handle(slog::record()), std::logic_error);
    EXPECT_THROW((void)h.enabled(slog::level::info), std::logic_error);
    EXPECT_FALSE(bool(slog::handler(EmptyableHandle())));
    int seen = 0;
    EmptyableHandle held(&seen);
    slog::handler a(held);
    slog::handler b{EmptyableHandle(held)};
    EXPECT_TRUE(bool(a));
    EXPECT_TRUE(a == b);
    a.handle(slog::record());
    b.handle(slog::record());
    EXPECT_EQ(seen, 2);
    EXPECT_TRUE(a.enabled(slog::level::debug));   // a state without enabled: every level
}

//--------------------------------------------------------------------
// record, attrs, value, message
//--------------------------------------------------------------------
TEST(SlogBoundary_Tests, TheDefaultRecordAndItsViews) {
    slog::record r;
    EXPECT_EQ(r.level(), slog::level::info);
    EXPECT_TRUE(r.message().empty());
    EXPECT_FALSE(r.has_source());
    EXPECT_EQ(r.source().line(), 0u);
    EXPECT_EQ(r.time().unix_nano(), 0);
    EXPECT_TRUE(r.empty());
    EXPECT_EQ(r.size(), 0u);
    EXPECT_TRUE(r.begin() == r.end());
    auto c = r.clone();
    EXPECT_TRUE(c.empty());
    EXPECT_TRUE(c.message().empty());
    auto cc = c.clone();   // a clone of a clone
    EXPECT_EQ(cc.level(), slog::level::info);
    slog::attrs::iterator i;
    EXPECT_TRUE(i == slog::attrs().end());
    slog::value v;
    EXPECT_EQ(v.type(), slog::value::kind::null);
    EXPECT_EQ(str(v.text()), "<nil>");
    EXPECT_EQ(str(v.json()), "null");
    EXPECT_THROW((void)v.as_bool(), std::logic_error);
    EXPECT_THROW((void)v.as_int(), std::logic_error);
    EXPECT_THROW((void)v.as_uint(), std::logic_error);
    EXPECT_THROW((void)v.as_double(), std::logic_error);
    EXPECT_THROW((void)v.as_string(), std::logic_error);
    EXPECT_THROW((void)v.as_duration(), std::logic_error);
    EXPECT_THROW((void)v.as_time(), std::logic_error);
    EXPECT_THROW((void)v.as_group(), std::logic_error);
}

TEST(SlogBoundary_Tests, TheValuesOfARecordAtTheirLimits) {
    slog::memory kept;
    slog::logger(kept).info("m", "i", INT64_MIN, "u", UINT64_MAX, "d", sgcl::duration::min(), slog::group("e"), "b", true);
    auto r = kept.records()[0];
    auto it = r.begin();
    EXPECT_EQ((*it).value().as_int(), INT64_MIN);
    EXPECT_EQ((*++it).value().as_uint(), UINT64_MAX);
    EXPECT_EQ((*++it).value().as_duration(), sgcl::duration::min());
    auto e = (*++it).value();
    EXPECT_EQ(e.type(), slog::value::kind::group);   // an empty group is kept, and left out by the formats
    EXPECT_TRUE(e.as_group().empty());
    EXPECT_EQ(str(e.text()), "[]");
    EXPECT_EQ(str(e.json()), "{}");
    EXPECT_TRUE((*++it).value().as_bool());
    EXPECT_TRUE(++it == r.end());
}

TEST(SlogBoundary_Tests, MessagesAtTheirBoundaries) {
    const char* none = nullptr;
    EXPECT_TRUE(slog::message(none).text().empty());
    EXPECT_TRUE(slog::message("").text().empty());
    const char unterminated[3] = {'a', 'b', 'c'};   // never read past its end
    EXPECT_EQ(str(slog::message(unterminated).text()), "abc");
    const char cut[4] = {'a', '\0', 'b', '\0'};   // to the first NUL
    EXPECT_EQ(str(slog::message(cut).text()), "a");
    const std::string inner("a\0b", 3);   // a std::string keeps its NUL
    EXPECT_EQ(slog::message(inner).text().size(), 3u);
    io::buffer out;
    slog::logger(out).info(inner);
    EXPECT_EQ(after_msg(text_of(out)), "\"a\\x00b\"");
}

namespace {
    // A described type whose construction from a bool throws: emplacing it
    // into a variant leaves the variant valueless by an exception
    struct SlogBoom {
        int x = 0;

        SlogBoom() = default;

        explicit SlogBoom(bool) {
            throw std::runtime_error("boom");
        }

        void describe(field_list& f) {
            f.add("x", x);
        }
    };

    struct HoldsBoom {
        int before = 0;
        sgcl::variant<int, SlogBoom> choice;

        void describe(field_list& f) {
            f.add("before", before);
            f.add("choice", choice);
        }
    };
}

// A variant valueless by an exception (quality-1 Q7): both renderers
// followed the null alternative (a null ValueOps) and crashed. Text writes
// <valueless>, JSON json.Marshal's form of a value it refuses (as cbor's
// encode refuses one), by the handlers and by a clone alike; a variant
// holding an alternative is written as that alternative
TEST(SlogBoundary_Tests, AValuelessVariant) {
    slog_test::FixedTime at(At);
    HoldsBoom held;
    held.before = 5;
    held.choice = 7;
    auto [text, json] = slog_test::both([&](const slog::logger& l) {
        l.info("m", "v", held);
    });
    EXPECT_TRUE(text.ends_with(" msg=m v.before=5 v.choice=7\n")) << text;
    EXPECT_TRUE(json.ends_with(",\"v\":{\"before\":5,\"choice\":7}}\n")) << json;
    try {
        held.choice.emplace<1>(true);
    } catch (const std::runtime_error&) {
    }
    ASSERT_TRUE(held.choice.valueless_by_exception());
    std::tie(text, json) = slog_test::both([&](const slog::logger& l) {
        l.info("m", "v", held);
        l.with("v", held).info("m");
    });
    const std::string first_text = text.substr(0, text.find('\n') + 1);
    EXPECT_EQ(first_text, text.substr(text.find('\n') + 1));
    const std::string first_json = json.substr(0, json.find('\n') + 1);
    EXPECT_EQ(first_json, json.substr(json.find('\n') + 1));
    EXPECT_TRUE(first_text.ends_with(" msg=m v.before=5 v.choice=<valueless>\n")) << first_text;
    EXPECT_TRUE(first_json.ends_with(",\"v\":{\"before\":5,\"choice\":\"!ERROR:json: unsupported value: valueless variant\"}}\n")) << first_json;
    EXPECT_TRUE(encoding::json::parse(string(first_json)).has_value());
    slog::memory kept;
    slog::logger(kept).info("m", "v", held);
    const slog::value v = (*kept.records()[0].begin()).value();
    EXPECT_EQ(std::string(v.text().as_string_view()), "[before=5 choice=<valueless>]");
    EXPECT_EQ(std::string(v.json().as_string_view()), "{\"before\":5,\"choice\":\"!ERROR:json: unsupported value: valueless variant\"}");
}
