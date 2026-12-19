//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The token readers and writers of json, csv and xml on a thread's stack,
// driven by their task forms from that thread (DESIGN 866, 870). `x.async_y()
// .wait()` runs the whole task on a worker of the pool; a reader or a writer
// that is a value on the caller's stack then took the task's writes of its
// tracked words (the block's slice, the error, the stage of a flush) into
// another thread's stack: RULES 3.1, which a build with assertions reports
// (the engine's placement assertion) and an optimized build races with the
// collector's scan of that stack. A handle's task writes the managed state
// the handle's word holds, so the form is right wherever the handle lies.
// On c71907527, in a build with assertions (agent-debug), the xml reader's
// first case and every case whose task keeps an error (an error is made in
// the object: a tracked word constructed there) end on the placement
// assertion; the other cases pass there, since the assertion sees a tracked
// word constructed, not one assigned, yet their tasks assign the reader's
// block and the writer's stage in the same stack. They pass on the handles.
// Only the forms these tests use exist on both, so the file compiles on
// either. Every task form of the three readers is driven so (async_next,
// async_more, async_peek, async_read of a value and of a T, through a
// mapper too, async_skip, async_read_header) and csv's rows(), whose
// generator reads through the state; the writers' only task form is
// async_flush: each of them reaches the state through its word, and only a
// build with assertions would see one that did not.
#include <tests/types.h>
#include <sgcl/encoding/csv.h>
#include <sgcl/encoding/json.h>
#include <sgcl/encoding/xml.h>
#include <sgcl/io/stream.h>

using namespace sgcl;
using namespace sgcl::encoding;

namespace {
    // A record of the program's, for the typed forms
    struct StackPt {
        int x = 0;

        void describe(field_list& f) {
            f.add("x", x);
        }
    };

    sgcl::mapper<StackPt> stack_pt_mapper() {
        return sgcl::mapper<StackPt>({{"x", &StackPt::x, &StackPt::x}});
    }

    // The text of a buffer
    std::string text_of(const io::buffer& b) {
        return std::string(b.text().as_string_view());
    }

    // A stream that refuses every write: the writer's flush keeps the error
    struct Refusing {
        using families = sgcl::families<io::family::writer>;

        expected<size_t, io::error> write(span<const byte>) {
            return unexpected(io::error(std::make_error_code(std::errc::broken_pipe), "write", "refusing"));
        }
    };

    template<class W>
    W refused_writer() {
        return W(io::writer(make_tracked<Refusing>()));
    }
}

// [1, {"a": "b"}, true]: [ 1 { a b } true ] (RFC 8259's structural
// characters and values, a key a token of its own), from a stream: the first
// token in a task, the rest on the thread
TEST(EncodingTokenStack_Tests, AJsonReaderOnTheStackTakesTheTaskForm) {
    io::buffer src{string(R"([1, {"a": "b"}, true])")};
    json::reader r{io::reader(src)};
    size_t n = r.async_next().wait() ? 1 : 0;
    while (r.next()) {
        ++n;
    }
    EXPECT_FALSE(r.last_error());
    EXPECT_EQ(n, 8u);
}

// x,y and 1,2: two records (RFC 4180; no header unless one is read)
TEST(EncodingTokenStack_Tests, ACsvReaderOnTheStackTakesTheTaskForm) {
    io::buffer src{string("x,y\n1,2\n")};
    csv::reader r{io::reader(src)};
    size_t n = r.async_next().wait() ? 1 : 0;
    while (r.next()) {
        ++n;
    }
    EXPECT_FALSE(r.last_error());
    EXPECT_EQ(n, 2u);
}

// <a>t</a>: the start, the text, the end
TEST(EncodingTokenStack_Tests, AnXmlReaderOnTheStackTakesTheTaskForm) {
    io::buffer src{string("<a>t</a>")};
    xml::reader r{io::reader(src)};
    size_t n = r.async_next().wait() ? 1 : 0;
    while (r.next()) {
        ++n;
    }
    EXPECT_FALSE(r.last_error());
    EXPECT_EQ(n, 3u);
}

// [1] and the line ending json::writer puts after a value at the top level
// (its page: a stream of values, as Go's Encoder writes it)
TEST(EncodingTokenStack_Tests, AJsonWriterOnTheStackTakesTheTaskForm) {
    io::buffer out;
    json::writer w{io::writer(out)};
    w.begin_array().value(1).end_array();
    EXPECT_TRUE(w.async_flush().wait());
    EXPECT_EQ(text_of(out), "[1]\n");
}

TEST(EncodingTokenStack_Tests, ACsvWriterOnTheStackTakesTheTaskForm) {
    io::buffer out;
    csv::writer w{io::writer(out)};
    w.write({string("x"), string("y")});
    EXPECT_TRUE(w.async_flush().wait());
    EXPECT_EQ(text_of(out), "x,y\n");
}

TEST(EncodingTokenStack_Tests, AnXmlWriterOnTheStackTakesTheTaskForm) {
    io::buffer out;
    xml::writer w{io::writer(out)};
    w.start(string("a")).text(string("t")).end();
    EXPECT_TRUE(w.async_flush().wait());
    EXPECT_EQ(text_of(out), "<a>t</a>");
}

// A damaged input whose error the task finds: the error kept in the reader
// (a write of an error, tracked words, by the task: on c71907527 into the
// test's stack)
TEST(EncodingTokenStack_Tests, AJsonReaderOnTheStackKeepsTheTaskFormsError) {
    io::buffer src{string("]")};
    json::reader r{io::reader(src)};
    EXPECT_FALSE(r.async_next().wait());
    ASSERT_TRUE(r.last_error());
    EXPECT_EQ(r.last_error()->code(), errc::syntax);
    EXPECT_FALSE(r.next());
}

// a"b: a quote in an unquoted field (RFC 4180 section 2, rule 5)
TEST(EncodingTokenStack_Tests, ACsvReaderOnTheStackKeepsTheTaskFormsError) {
    io::buffer src{string("a\"b\n")};
    csv::reader r{io::reader(src)};
    EXPECT_FALSE(r.async_next().wait());
    ASSERT_TRUE(r.last_error());
    EXPECT_FALSE(r.next());
}

// <a></b>: an end tag that does not match the start (XML 1.0 section 3, WFC
// Element Type Match), after the start the task gives
TEST(EncodingTokenStack_Tests, AnXmlReaderOnTheStackKeepsTheTaskFormsError) {
    io::buffer src{string("<a></b>")};
    xml::reader r{io::reader(src)};
    EXPECT_TRUE(r.async_next().wait());
    EXPECT_FALSE(r.async_next().wait());
    ASSERT_TRUE(r.last_error());
    EXPECT_FALSE(r.next());
}

// The stream's failure kept by the writer the task flushes
TEST(EncodingTokenStack_Tests, AJsonWriterOnTheStackKeepsTheTaskFormsError) {
    auto w = refused_writer<json::writer>();
    w.begin_array().value(1).end_array();
    auto r = w.async_flush().wait();
    ASSERT_FALSE(r);
    EXPECT_EQ(r.error().code(), std::make_error_code(std::errc::broken_pipe));
    EXPECT_FALSE(w.flush());
}

TEST(EncodingTokenStack_Tests, ACsvWriterOnTheStackKeepsTheTaskFormsError) {
    auto w = refused_writer<csv::writer>();
    w.write({string("x"), string("y")});
    auto r = w.async_flush().wait();
    ASSERT_FALSE(r);
    EXPECT_EQ(r.error().code(), std::make_error_code(std::errc::broken_pipe));
    EXPECT_FALSE(w.flush());
}

TEST(EncodingTokenStack_Tests, AnXmlWriterOnTheStackKeepsTheTaskFormsError) {
    auto w = refused_writer<xml::writer>();
    w.start(string("a")).end();
    auto r = w.async_flush().wait();
    ASSERT_FALSE(r);
    EXPECT_EQ(r.error().code(), std::make_error_code(std::errc::broken_pipe));
    EXPECT_FALSE(w.flush());
}

// [1, {"a": "b"}, true] (RFC 8259): a value follows at the top level
// (async_more), read whole as the parse of the same text gives it
// (async_read); then nothing more and nothing to skip
TEST(EncodingTokenStack_Tests, AJsonReaderOnTheStackTakesEveryTaskForm) {
    const string text(R"([1, {"a": "b"}, true])");
    io::buffer src{text};
    json::reader r{io::reader(src)};
    EXPECT_TRUE(r.async_more().wait());
    auto v = r.async_read().wait();
    ASSERT_TRUE(v);
    EXPECT_EQ(*v, json::parse(text).value());
    EXPECT_FALSE(r.async_more().wait());
    EXPECT_FALSE(r.async_skip().wait());
    EXPECT_FALSE(r.last_error());
}

// {"x": 7} three times: a T, a T through a mapper, a value skipped
TEST(EncodingTokenStack_Tests, AJsonReaderOnTheStackTakesTheTypedTaskForms) {
    io::buffer src{string(R"({"x": 7} {"x": 8} {"x": 9})")};
    json::reader r{io::reader(src)};
    auto a = r.async_read<StackPt>().wait();
    ASSERT_TRUE(a);
    EXPECT_EQ(a->x, 7);
    auto b = r.async_read(stack_pt_mapper()).wait();
    ASSERT_TRUE(b);
    EXPECT_EQ(b->x, 8);
    EXPECT_TRUE(r.async_skip().wait());
    EXPECT_FALSE(r.async_read<StackPt>().wait());
    EXPECT_FALSE(r.last_error());
}

// x, then 7 and 8 (RFC 4180, the first record a header): the header, a T, a
// T through a mapper
TEST(EncodingTokenStack_Tests, ACsvReaderOnTheStackTakesEveryTaskForm) {
    io::buffer src{string("x\n7\n8\n")};
    csv::reader r{io::reader(src)};
    auto h = r.async_read_header().wait();
    ASSERT_TRUE(h);
    EXPECT_EQ(h->size(), 1u);
    auto a = r.async_read<StackPt>().wait();
    ASSERT_TRUE(a);
    EXPECT_EQ(a->x, 7);
    auto b = r.async_read(stack_pt_mapper()).wait();
    ASSERT_TRUE(b);
    EXPECT_EQ(b->x, 8);
    EXPECT_FALSE(r.async_read<StackPt>().wait());
    EXPECT_FALSE(r.last_error());
}

// x,y then 1,2 and 3,4: three records through the range of rows()
TEST(EncodingTokenStack_Tests, ACsvReaderOnTheStackGivesItsRows) {
    io::buffer src{string("x,y\n1,2\n3,4\n")};
    csv::reader r{io::reader(src)};
    size_t n = 0;
    for (auto row : r.rows()) {
        EXPECT_EQ(row.size(), 2u);
        ++n;
    }
    EXPECT_EQ(n, 3u);
    EXPECT_FALSE(r.last_error());
}

// <r><a>t</a><b/></r> (XML 1.0): the start of r peeked and taken, the node
// a read whole, the node b skipped, the end of r
TEST(EncodingTokenStack_Tests, AnXmlReaderOnTheStackTakesEveryTaskForm) {
    io::buffer src{string("<r><a>t</a><b/></r>")};
    xml::reader r{io::reader(src)};
    auto p = r.async_peek().wait();
    ASSERT_TRUE(p);
    EXPECT_EQ(p->type(), xml::token::kind::start_element);
    EXPECT_TRUE(r.async_next().wait());
    auto a = r.async_read().wait();
    ASSERT_TRUE(a);
    EXPECT_EQ(a->name(), "a");
    EXPECT_EQ(a->text(), "t");
    EXPECT_TRUE(r.async_skip().wait());
    auto end = r.async_next().wait();
    ASSERT_TRUE(end);
    EXPECT_EQ(end->type(), xml::token::kind::end_element);
    EXPECT_FALSE(r.last_error());
}

// <r><p><x>7</x></p><p><x>8</x></p></r>: past r's start, a T and a T
// through a mapper
TEST(EncodingTokenStack_Tests, AnXmlReaderOnTheStackTakesTheTypedTaskForms) {
    io::buffer src{string("<r><p><x>7</x></p><p><x>8</x></p></r>")};
    xml::reader r{io::reader(src)};
    EXPECT_TRUE(r.async_next().wait());
    auto a = r.async_read<StackPt>().wait();
    ASSERT_TRUE(a);
    EXPECT_EQ(a->x, 7);
    auto b = r.async_read(stack_pt_mapper()).wait();
    ASSERT_TRUE(b);
    EXPECT_EQ(b->x, 8);
    EXPECT_FALSE(r.last_error());
}
