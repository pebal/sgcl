//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The CSV, JSON and XML writers after their stream failed (DESIGN 408): the
// failure is kept, every later flush gives it, and what the program goes
// on writing is dropped, not gathered for a flush that never writes —
// memory a long-running writer would hold without bound. The text is
// plain memory: measured by the memory meter on the writing thread alone
// (tests/common/memory_meter.h: the program's operator new counted per
// thread), the most it held at once while the records were written. It was
// the system allocator's bytes in use, the whole process's: a thread of the
// library's (a scheduler's worker, the collector's releaser) allocating in
// the window counted as the writer's, and on a loaded machine the XML case
// read 1 086 080 B against the 1 MB bound (fix-perf-mime, 2026-10-13),
// what the writer itself holds being a few KB.
#include <tests/encoding/common.h>
#include <tests/common/memory_meter.h>

using namespace enc_test;
using sgcl::encoding::csv;
using sgcl::encoding::errc;
using sgcl::encoding::json;
using sgcl::encoding::xml;
using sgcl::string;

namespace {
    // 2000 records of 4 KB: 8 MB a writer that gathers would hold
    constexpr int Records = 2000;
    const std::string& field() {
        static const std::string f(4096, 'x');
        return f;
    }

    constexpr size_t Allowed = size_t(1) << 20;
}

TEST(EncodingWriters_Tests, CsvDropsWhatComesAfterItsStreamFailed) {
    if (!memory_meter::unmanaged_counted()) {
        GTEST_SKIP() << "this program's operator new is its own";
    }
    // no cycle while the writers are measured: the collector's own lists
    // are the system allocator's too, and a cycle in the window (more likely
    // on a loaded machine) read as the writer's memory
    sgcl::collector::stepper quiet;
    sgcl::tracked_ptr out = make_tracked<flaky>();
    csv::writer w(out);
    w.write({"a", "b"});
    out->fail_next = 1;
    auto f = w.flush();
    ASSERT_FALSE(f);
    memory_meter held;
    string text(field());
    for (int i = 0; i < Records; ++i) {
        w.write({text, text});
    }
    held.stop();
    EXPECT_LT(held.unmanaged().peak_bytes, Allowed) << held.describe();
    auto again = w.flush();
    ASSERT_FALSE(again);
    EXPECT_EQ(again.error().path(), "flaky");
    EXPECT_EQ(out->text, "");
    // in a task, the same
    auto t = sgcl::async::spawn([]() -> sgcl::async::task<size_t> {
        sgcl::tracked_ptr out = make_tracked<flaky>();
        csv::writer w(out);
        w.write({"a"});
        out->fail_next = 1;
        if (co_await w.async_flush()) {
            co_return SIZE_MAX;
        }
        memory_meter held;
        string text(field());
        for (int i = 0; i < Records; ++i) {
            w.write({text});
        }
        held.stop();
        if (co_await w.async_flush() || !out->text.empty()) {
            co_return SIZE_MAX;
        }
        co_return held.unmanaged().peak_bytes;
    }());
    EXPECT_LT(t.wait(), Allowed);
    sgcl::async::scheduler::stop();
}

TEST(EncodingWriters_Tests, JsonDropsWhatComesAfterItsStreamFailed) {
    if (!memory_meter::unmanaged_counted()) {
        GTEST_SKIP() << "this program's operator new is its own";
    }
    // no cycle while the writers are measured: the collector's own lists
    // are the system allocator's too, and a cycle in the window (more likely
    // on a loaded machine) read as the writer's memory
    sgcl::collector::stepper quiet;
    sgcl::tracked_ptr out = make_tracked<flaky>();
    json::writer w(out);
    w.value(1);
    out->fail_next = 1;
    auto f = w.flush();
    ASSERT_FALSE(f);
    EXPECT_EQ(f.error().path(), "flaky");
    memory_meter held;
    string text(field());
    for (int i = 0; i < Records; ++i) {
        w.begin_object().key("k").value(text).end_object();
    }
    held.stop();
    EXPECT_LT(held.unmanaged().peak_bytes, Allowed) << held.describe();
    auto again = w.flush();
    ASSERT_FALSE(again);
    EXPECT_EQ(again.error().path(), "flaky");   // the stream's failure, not a mistake of the structure
    EXPECT_EQ(again.error().code(), std::make_error_code(std::errc::timed_out));
    EXPECT_EQ(out->text, "");
    auto t = sgcl::async::spawn([]() -> sgcl::async::task<size_t> {
        sgcl::tracked_ptr out = make_tracked<flaky>();
        json::writer w(out);
        w.value(1);
        out->fail_next = 1;
        if (co_await w.async_flush()) {
            co_return SIZE_MAX;
        }
        memory_meter held;
        string text(field());
        for (int i = 0; i < Records; ++i) {
            w.value(text);
        }
        held.stop();
        auto again = co_await w.async_flush();
        if (again || again.error().path() != "flaky" || !out->text.empty()) {
            co_return SIZE_MAX;
        }
        co_return held.unmanaged().peak_bytes;
    }());
    EXPECT_LT(t.wait(), Allowed);
    sgcl::async::scheduler::stop();
}

TEST(EncodingWriters_Tests, XmlDropsWhatComesAfterItsStreamFailed) {
    if (!memory_meter::unmanaged_counted()) {
        GTEST_SKIP() << "this program's operator new is its own";
    }
    // no cycle while the writers are measured: the collector's own lists
    // are the system allocator's too, and a cycle in the window (more likely
    // on a loaded machine) read as the writer's memory
    sgcl::collector::stepper quiet;
    sgcl::tracked_ptr out = make_tracked<flaky>();
    xml::writer w(out);
    w.start("log");
    out->fail_next = 1;
    auto f = w.flush();
    ASSERT_FALSE(f);
    EXPECT_EQ(f.error().path(), "flaky");
    EXPECT_FALSE(w.last_error());   // no mistake of the document's (XmlWriter_Tests.AFailingStream)
    memory_meter held;
    string text(field());
    for (int i = 0; i < Records; ++i) {
        w.start("entry").attribute("v", text).text(text).end();
    }
    held.stop();
    EXPECT_LT(held.unmanaged().peak_bytes, Allowed) << held.describe();
    auto again = w.flush();
    ASSERT_FALSE(again);
    EXPECT_EQ(again.error().path(), "flaky");
    EXPECT_EQ(again.error().code(), std::make_error_code(std::errc::timed_out));
    EXPECT_EQ(out->text, "");
    EXPECT_FALSE(w.last_error());
    auto t = sgcl::async::spawn([]() -> sgcl::async::task<size_t> {
        sgcl::tracked_ptr out = make_tracked<flaky>();
        xml::writer w(out);
        w.start("log");
        out->fail_next = 1;
        if (co_await w.async_flush()) {
            co_return SIZE_MAX;
        }
        memory_meter held;
        string text(field());
        for (int i = 0; i < Records; ++i) {
            w.start("e").text(text).end();
        }
        held.stop();
        auto again = co_await w.async_flush();
        if (again || again.error().path() != "flaky" || !out->text.empty()) {
            co_return SIZE_MAX;
        }
        co_return held.unmanaged().peak_bytes;
    }());
    EXPECT_LT(t.wait(), Allowed);
    sgcl::async::scheduler::stop();
}

// The success path is the same: a writer whose stream works writes all
TEST(EncodingWriters_Tests, AWorkingStreamGetsEverything) {
    sgcl::tracked_ptr c = make_tracked<sink>();
    csv::writer cw(c);
    sgcl::tracked_ptr j = make_tracked<sink>();
    json::writer jw(j);
    sgcl::tracked_ptr x = make_tracked<sink>();
    xml::writer xw(x);
    for (int i = 0; i < 3; ++i) {
        cw.write({"a", "b"});
        ASSERT_TRUE(cw.flush());
        jw.value(i);
        ASSERT_TRUE(jw.flush());
        xw.start("e").end();
        ASSERT_TRUE(xw.flush());
    }
    EXPECT_EQ(c->text, "a,b\na,b\na,b\n");
    EXPECT_EQ(j->text, "0\n1\n2\n");
    EXPECT_EQ(x->text, "<e/><e/><e/>");
    EXPECT_FALSE(xw.last_error());
}
