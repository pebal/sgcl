//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The token readers and writers of json, csv and xml as handles of one word
// (DESIGN 866, 870): a copy is the same reader or writer, a moved-from one
// too; an empty handle answers operator bool and == and throws
// std::logic_error, naming its type, for every other operation, its task
// forms at the call; atomic<H> holds one; a program's stream that holds the
// handle whose state holds the stream is collected with it; a task made by a
// handle keeps the state when the handle is gone. The boundaries of each:
// default-constructed, moved from, the empty input, one token, a damaged
// input's error kept.
#include <tests/types.h>
#include <tests/common/plain_bytes.h>
#include <sgcl/async/coroutine.h>
#include <sgcl/async/event.h>
#include <sgcl/async/executor.h>
#include <sgcl/async/timeout.h>
#include <sgcl/core/atomic.h>
#include <sgcl/core/weak_ptr.h>
#include <sgcl/encoding/csv.h>
#include <sgcl/encoding/json.h>
#include <sgcl/encoding/xml.h>
#include <sgcl/io/stream.h>

#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <new>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

using namespace sgcl;
using namespace sgcl::encoding;

namespace {
    // A record of the program's, for the typed forms
    struct Pt {
        int x = 0;

        void describe(field_list& f) {
            f.add("x", x);
        }
    };

    // A record of a kind CSV has no text for (a field that is a sequence)
    struct Listed {
        sgcl::vector<int> list;

        void describe(field_list& f) {
            f.add("list", list);
        }
    };

    std::string text_of(const io::buffer& b) {
        return std::string(b.text().as_string_view());
    }

    // The operation f on an empty handle: std::logic_error naming the type
    template<class F>
    void expect_empty(F&& f, std::string_view type, const char* what) {
        try {
            (void)f();
            ADD_FAILURE() << what << ": no exception";
        } catch (const std::invalid_argument& e) {
            ADD_FAILURE() << what << ": invalid_argument, not the empty handle's logic_error: " << e.what();
        } catch (const std::logic_error& e) {
            EXPECT_NE(std::string_view(e.what()).find(type), std::string_view::npos) << what << ": " << e.what();
        }
    }

    // A stream of the program's that holds the token reader reading it: the
    // reader's state holds the stream (io::reader), the stream the reader
    template<class R>
    struct BackSource {
        using families = sgcl::families<io::family::reader>;

        std::string text;
        size_t at = 0;
        R back;

        expected<size_t, io::error> read(span<byte> out) {
            const size_t n = std::min(out.size(), text.size() - at);
            for (size_t i = 0; i < n; ++i) {
                out[i] = byte(text[at + i]);
            }
            at += n;
            return n;
        }
    };

    // The same for a writer
    template<class W>
    struct BackSink {
        using families = sgcl::families<io::family::writer>;

        std::string text;
        W back;

        expected<size_t, io::error> write(span<const byte> in) {
            for (byte b : in) {
                text += char(b);
            }
            return in.size();
        }
    };

    // The tokens left
    template<class R>
    size_t count(const R& r) {
        size_t n = 0;
        while (r.next()) {
            ++n;
        }
        return n;
    }

    // One token of each writer, and its text: RFC 8259 and json::writer's
    // line ending after a value at the top level (as Go's Encoder writes
    // it); a record of one field (RFC 4180); an element without content,
    // which xml::writer writes <a/> (its page)
    void write_one(const json::writer& w) {
        w.value(1);
    }

    void write_one(const csv::writer& w) {
        w.write({string("a")});
    }

    void write_one(const xml::writer& w) {
        w.start(string("a")).end();
    }

    template<class W>
    constexpr const char* one_text() {
        if constexpr (std::is_same_v<W, json::writer>) {
            return "1\n";
        } else if constexpr (std::is_same_v<W, csv::writer>) {
            return "a\n";
        } else {
            return "<a/>";
        }
    }

    // A mistake each writer keeps and reports at flush: an end of an array
    // with none open (json), a record of a kind CSV has no text for, an end
    // with no element open (xml)
    void write_wrong(const json::writer& w) {
        w.end_array();
    }

    void write_wrong(const csv::writer& w) {
        w.write(Listed{{1, 2}});
    }

    void write_wrong(const xml::writer& w) {
        w.end();
    }
}

// --- the protocol of a handle ---

static_assert(sizeof(json::reader) == sizeof(void*) && sizeof(json::writer) == sizeof(void*));
static_assert(sizeof(csv::reader) == sizeof(void*) && sizeof(csv::writer) == sizeof(void*));
static_assert(sizeof(xml::reader) == sizeof(void*) && sizeof(xml::writer) == sizeof(void*));
static_assert(sgcl::req::handle<json::reader> && sgcl::req::handle<json::writer>);
static_assert(sgcl::req::handle<csv::reader> && sgcl::req::handle<csv::writer>);
static_assert(sgcl::req::handle<xml::reader> && sgcl::req::handle<xml::writer>);
static_assert(std::is_nothrow_default_constructible_v<json::reader> && std::is_nothrow_copy_constructible_v<json::reader>
              && std::is_nothrow_copy_assignable_v<json::reader>);
static_assert(std::is_nothrow_default_constructible_v<csv::writer> && std::is_nothrow_copy_constructible_v<xml::writer>);
static_assert(!std::is_convertible_v<json::reader, bool> && std::is_constructible_v<bool, json::reader>);

template<class H>
void atomic_case(const H& h) {
    sgcl::atomic<H> at(h);
    EXPECT_TRUE(at.load() == h);
    at.store(H());
    EXPECT_FALSE(at.load());
    H expected = H();
    EXPECT_TRUE(at.compare_exchange_strong(expected, h));
    EXPECT_TRUE(at.load() == h);
}

TEST(EncodingTokenHandles_Tests, AnAtomicHoldsEach) {
    atomic_case(json::reader(string("[1]")));
    atomic_case(csv::reader(string("a\n")));
    atomic_case(xml::reader(string("<a/>")));
    io::buffer out;
    atomic_case(json::writer{io::writer(out)});
    atomic_case(csv::writer{io::writer(out)});
    atomic_case(xml::writer{io::writer(out)});
    // the reader loaded reads where the one stored is
    json::reader r(string("[1, 2]"));
    sgcl::atomic<json::reader> shared(r);
    ASSERT_TRUE(r.next());
    EXPECT_EQ(count(shared.load()), 3u);   // 1 2 ]
}

// --- a copy is the same reader ---

// [1, 2]: [ 1 2 ] (RFC 8259); x, 1, 2: three records (RFC 4180, no header
// unless one is read); <a><b/>t</a>: the start of a, of b, the end of b, the
// text, the end of a (the empty-element tag gives its start and its end)
TEST(EncodingTokenHandles_Tests, ACopyOfAReaderSharesThePosition) {
    auto shares = [](auto a, size_t total) {
        auto b = a;
        EXPECT_TRUE(a == b);
        ASSERT_TRUE(a.next());
        ASSERT_TRUE(b.next());   // the second token
        EXPECT_EQ(count(a), total - 2);
        EXPECT_FALSE(b.next());
        EXPECT_EQ(&a.last_error(), &b.last_error());   // one state
    };
    shares(json::reader(string("[1, 2]")), 4);
    shares(csv::reader(string("x\n1\n2\n")), 3);
    shares(xml::reader(string("<a><b/>t</a>")), 5);
    json::reader j(string("[1, 2]"));
    auto k = j;
    ASSERT_TRUE(j.next());
    EXPECT_EQ(j.offset(), k.offset());
    EXPECT_EQ(k.depth(), 1u);
    xml::reader x(string("<a><b/></a>"));
    auto y = x;
    ASSERT_TRUE(x.next());
    auto peeked = y.peek();
    ASSERT_TRUE(peeked);
    EXPECT_TRUE(peeked->is_start(string("b")));   // y peeks where x stopped
    auto taken = x.next();
    ASSERT_TRUE(taken);
    EXPECT_TRUE(taken->is_start(string("b")));    // and x takes what y peeked
}

TEST(EncodingTokenHandles_Tests, ACopyOfAWriterWritesIntoOneText) {
    auto shares = [](auto w, auto& out, const char* text) {
        auto copy = w;
        EXPECT_TRUE(copy == w);
        write_one(w);
        EXPECT_TRUE(copy.flush());
        EXPECT_EQ(text_of(out), text);
        EXPECT_TRUE(w.flush());   // nothing more: the text was handed over once
        EXPECT_EQ(text_of(out), text);
    };
    io::buffer a;
    shares(json::writer{io::writer(a)}, a, "1\n");
    io::buffer b;
    shares(csv::writer{io::writer(b)}, b, "a\n");
    io::buffer c;
    shares(xml::writer{io::writer(c)}, c, "<a/>");
}

// A flush of more than the room a writer keeps (an io block, 8 KiB: DESIGN
// 561 (2), 870 point 5) gives the room back; the writer writes on, from an
// empty text
TEST(EncodingTokenHandles_Tests, AWriterWritesOnAfterAFlushPastTheRoomItKeeps) {
    std::string big(size_t(100) << 10, 'q');
    io::buffer a;
    json::writer jw{io::writer(a)};
    jw.value(string(big));
    ASSERT_TRUE(jw.flush());
    jw.value(1);
    ASSERT_TRUE(jw.flush());
    EXPECT_EQ(text_of(a), "\"" + big + "\"\n1\n");
    io::buffer b;
    csv::writer cw{io::writer(b)};
    cw.write({string(big)});
    ASSERT_TRUE(cw.flush());
    write_one(cw);
    ASSERT_TRUE(cw.flush());
    EXPECT_EQ(text_of(b), big + "\na\n");
    io::buffer c;
    xml::writer xw{io::writer(c)};
    xw.start(string("r")).text(string(big));
    ASSERT_TRUE(xw.flush());
    xw.end();
    ASSERT_TRUE(xw.flush());
    EXPECT_EQ(text_of(c), "<r>" + big + "</r>");
}

namespace {
    // The room of a writer's text after a flush: its block's capacity
    // (TextBlock, and the std::string xml::writer had); a JsonText, before
    // TextBlock, has no capacity() and tells it by giving its emptied block
    // back (the code before b4267d97a, where the test fails)
    template<class Text>
    size_t room_of(Text& t) {
        if constexpr (requires { t.capacity(); }) {
            return t.capacity();
        } else {
            size_t capacity = 0;
            (void)t.give_back(capacity);
            return capacity;
        }
    }

    template<class W>
    auto& text_of_writer(const W& w) {
        auto& core = *sgcl::detail::HandleWord::word(w);
        if constexpr (std::is_same_v<W, json::writer>) {
            return core.out.text();
        } else {
            return core.out.out;
        }
    }
}

// What a flush leaves of the room (DESIGN 561 (2), 870 point 5): 400 values
// of 100 characters, a text of about 41 000 grown by doubling from 256 into
// a block of 64 KiB, give their block back; an io block (8 KiB) at most is
// kept for the writes after it — 30 such values, about 3 100 characters,
// keep their block (4 KiB), and the next 30 write into it again.
// json::writer kept 64 KiB before b4267d97a: the test fails there.
TEST(EncodingTokenHandles_Tests, AFlushGivesBackTheRoomPastAnIoBlock) {
    const size_t keep = sgcl::config::io_buffer_size;
    const string v(std::string(100, 'q'));
    auto json_values = [&](const json::writer& w, size_t n) {
        w.begin_array();
        for (size_t i = 0; i < n; ++i) {
            w.value(v);
        }
        w.end_array();
    };
    io::buffer a;
    json::writer jw{io::writer(a)};
    json_values(jw, 400);
    ASSERT_TRUE(jw.flush());
    EXPECT_LT(room_of(text_of_writer(jw)), size_t(256));   // past the io block: given back (a block is 256 at least)
    json_values(jw, 30);
    ASSERT_TRUE(jw.flush());
    const size_t room = room_of(text_of_writer(jw));
    EXPECT_GT(room, size_t(3000));                         // within it: kept
    EXPECT_LE(room, keep);
    json_values(jw, 30);
    ASSERT_TRUE(jw.flush());
    EXPECT_EQ(room_of(text_of_writer(jw)), room);          // and written into again
    EXPECT_EQ(text_of(a).size(), size_t(400 * 103 + 2 + 2 * (30 * 103 + 2)));   // "…", per value; [ ] and the line's end per array
    io::buffer c;
    xml::writer xw{io::writer(c)};
    xw.start(string("r"));
    for (size_t i = 0; i < 400; ++i) {
        xw.text(v);
    }
    ASSERT_TRUE(xw.flush());
    EXPECT_LT(room_of(text_of_writer(xw)), size_t(256));   // (the std::string before TextBlock kept its inline 22)
    for (size_t i = 0; i < 30; ++i) {
        xw.text(v);
    }
    ASSERT_TRUE(xw.flush());
    const size_t xroom = room_of(text_of_writer(xw));
    EXPECT_GT(xroom, size_t(3000));
    EXPECT_LE(xroom, keep);
    for (size_t i = 0; i < 30; ++i) {
        xw.text(v);
    }
    xw.end();
    ASSERT_TRUE(xw.flush());
    EXPECT_EQ(room_of(text_of_writer(xw)), xroom);
    EXPECT_EQ(text_of(c), "<r>" + std::string(460 * 100, 'q') + "</r>");
}

// --- an empty handle ---

TEST(EncodingTokenHandles_Tests, AnEmptyJsonReaderThrowsOnEveryOperation) {
    const json::reader r;
    EXPECT_FALSE(r);
    EXPECT_TRUE(r == json::reader());
    EXPECT_FALSE(r == json::reader(string("1")));
    const auto type = "encoding::json::reader";
    expect_empty([&] { return r.last_error().has_value(); }, type, "last_error");
    expect_empty([&] { return r.offset(); }, type, "offset");
    expect_empty([&] { return r.depth(); }, type, "depth");
    expect_empty([&] { return r.next(); }, type, "next");
    expect_empty([&] { return r.async_next(); }, type, "async_next");
    expect_empty([&] { return r.more(); }, type, "more");
    expect_empty([&] { return r.async_more(); }, type, "async_more");
    expect_empty([&] { return r.read(); }, type, "read");
    expect_empty([&] { return r.async_read(); }, type, "async_read");
    expect_empty([&] { return r.read<Pt>(); }, type, "read<T>");
    expect_empty([&] { return r.async_read<Pt>(); }, type, "async_read<T>");
    expect_empty([&] { return r.read(mapper<Pt>()); }, type, "read(mapper)");
    expect_empty([&] { return r.async_read(mapper<Pt>()); }, type, "async_read(mapper)");
    expect_empty([&] { return r.skip(); }, type, "skip");
    expect_empty([&] { return r.async_skip(); }, type, "async_skip");
}

TEST(EncodingTokenHandles_Tests, AnEmptyCsvReaderThrowsOnEveryOperation) {
    const csv::reader r;
    EXPECT_FALSE(r);
    EXPECT_TRUE(r == csv::reader());
    const auto type = "encoding::csv::reader";
    expect_empty([&] { return r.read_header(); }, type, "read_header");
    expect_empty([&] { return r.next(); }, type, "next");
    expect_empty([&] { return r.rows(); }, type, "rows");
    expect_empty([&] { return r.read<Pt>(); }, type, "read<T>");
    expect_empty([&] { return r.async_next(); }, type, "async_next");
    expect_empty([&] { return r.async_read_header(); }, type, "async_read_header");
    expect_empty([&] { return r.async_read<Pt>(); }, type, "async_read<T>");
    expect_empty([&] { return r.read(mapper<Pt>()); }, type, "read(mapper)");
    expect_empty([&] { return r.async_read(mapper<Pt>()); }, type, "async_read(mapper)");
    expect_empty([&] { return r.last_error().has_value(); }, type, "last_error");
    expect_empty([&] { return r.header(); }, type, "header");
    expect_empty([&] { return r.line(); }, type, "line");
}

TEST(EncodingTokenHandles_Tests, AnEmptyXmlReaderThrowsOnEveryOperation) {
    const xml::reader r;
    EXPECT_FALSE(r);
    EXPECT_TRUE(r == xml::reader());
    const auto type = "encoding::xml::reader";
    expect_empty([&] { return r.last_error().has_value(); }, type, "last_error");
    expect_empty([&] { return r.offset(); }, type, "offset");
    expect_empty([&] { return r.depth(); }, type, "depth");
    expect_empty([&] { return r.next(); }, type, "next");
    expect_empty([&] { return r.async_next(); }, type, "async_next");
    expect_empty([&] { return r.peek(); }, type, "peek");
    expect_empty([&] { return r.async_peek(); }, type, "async_peek");
    expect_empty([&] { return r.read(); }, type, "read");
    expect_empty([&] { return r.async_read(); }, type, "async_read");
    expect_empty([&] { return r.read<Pt>(); }, type, "read<T>");
    expect_empty([&] { return r.async_read<Pt>(); }, type, "async_read<T>");
    expect_empty([&] { return r.read(mapper<Pt>()); }, type, "read(mapper)");
    expect_empty([&] { return r.async_read(mapper<Pt>()); }, type, "async_read(mapper)");
    expect_empty([&] { return r.skip(); }, type, "skip");
    expect_empty([&] { return r.async_skip(); }, type, "async_skip");
}

TEST(EncodingTokenHandles_Tests, AnEmptyJsonWriterThrowsOnEveryOperation) {
    const json::writer w;
    EXPECT_FALSE(w);
    EXPECT_TRUE(w == json::writer());
    const auto type = "encoding::json::writer";
    expect_empty([&] { return &w.begin_object(); }, type, "begin_object");
    expect_empty([&] { return &w.end_object(); }, type, "end_object");
    expect_empty([&] { return &w.begin_array(); }, type, "begin_array");
    expect_empty([&] { return &w.end_array(); }, type, "end_array");
    expect_empty([&] { return &w.key(string("k")); }, type, "key(string)");
    expect_empty([&] { return &w.key("k"); }, type, "key(literal)");
    expect_empty([&] { return &w.value(nullptr); }, type, "value(nullptr)");
    expect_empty([&] { return &w.value("t"); }, type, "value(const char*)");
    expect_empty([&] { return &w.value(1); }, type, "value(T)");
    expect_empty([&] { return &w.value(Pt{}, mapper_view<Pt>()); }, type, "value(v, view)");
    expect_empty([&] { return w.flush(); }, type, "flush");
    expect_empty([&] { return w.async_flush(); }, type, "async_flush");
}

TEST(EncodingTokenHandles_Tests, AnEmptyCsvWriterThrowsOnEveryOperation) {
    const csv::writer w;
    EXPECT_FALSE(w);
    EXPECT_TRUE(w == csv::writer());
    const auto type = "encoding::csv::writer";
    expect_empty([&] { return &w.use_crlf(); }, type, "use_crlf");
    expect_empty([&] { return &w.write({string("a")}); }, type, "write(list)");
    expect_empty([&] { return &w.write(csv::row()); }, type, "write(row)");
    expect_empty([&] { return &w.write(std::vector<std::string>{"a"}); }, type, "write(range)");
    expect_empty([&] { return &w.write(Pt{}); }, type, "write(T)");
    expect_empty([&] { return &w.write(Pt{}, mapper_view<Pt>()); }, type, "write(T, view)");
    expect_empty([&] { return w.flush(); }, type, "flush");
    expect_empty([&] { return w.async_flush(); }, type, "async_flush");
}

TEST(EncodingTokenHandles_Tests, AnEmptyXmlWriterThrowsOnEveryOperation) {
    const xml::writer w;
    EXPECT_FALSE(w);
    EXPECT_TRUE(w == xml::writer());
    const auto type = "encoding::xml::writer";
    expect_empty([&] { return &w.declaration(); }, type, "declaration");
    expect_empty([&] { return &w.start(string("a")); }, type, "start");
    expect_empty([&] { return &w.attribute(string("k"), string("v")); }, type, "attribute");
    expect_empty([&] { return &w.text(string("t")); }, type, "text");
    expect_empty([&] { return &w.cdata(string("t")); }, type, "cdata");
    expect_empty([&] { return &w.comment(string("t")); }, type, "comment");
    expect_empty([&] { return &w.instruction(string("go")); }, type, "instruction");
    expect_empty([&] { return &w.end(); }, type, "end");
    expect_empty([&] { return &w.value(string("p"), Pt{}); }, type, "value(name, T)");
    expect_empty([&] { return &w.value(string("p"), Pt{}, mapper_view<Pt>()); }, type, "value(name, v, view)");
    expect_empty([&] { return &w.node(xml()); }, type, "node");
    expect_empty([&] { return w.last_error().has_value(); }, type, "last_error");
    expect_empty([&] { return w.depth(); }, type, "depth");
    expect_empty([&] { return w.flush(); }, type, "flush");
    expect_empty([&] { return w.async_flush(); }, type, "async_flush");
}

// The constructors that keep a stream still refuse an empty one, with the
// invalid_argument they gave before (DESIGN 782)
TEST(EncodingTokenHandles_Tests, AnEmptyStreamIsRefused) {
    EXPECT_THROW(json::reader{io::reader()}, std::invalid_argument);
    EXPECT_THROW(csv::reader{io::reader()}, std::invalid_argument);
    EXPECT_THROW(xml::reader{io::reader()}, std::invalid_argument);
    EXPECT_THROW(json::writer{io::writer()}, std::invalid_argument);
    EXPECT_THROW(csv::writer{io::writer()}, std::invalid_argument);
    EXPECT_THROW(xml::writer{io::writer()}, std::invalid_argument);
    csv::options quote{.separator = '"'};
    EXPECT_THROW(csv::reader(string("a"), quote), std::invalid_argument);
    io::buffer out;
    EXPECT_THROW(csv::writer(io::writer(out), quote), std::invalid_argument);
}

// --- the boundaries ---

// Moved from: the same reader (a move of a handle copies its word)
TEST(EncodingTokenHandles_Tests, AReaderMovedFromIsTheSameReader) {
    auto moved = [](auto a, size_t total) {
        auto b = std::move(a);
        EXPECT_TRUE(a);
        EXPECT_TRUE(a == b);
        ASSERT_TRUE(a.next());
        EXPECT_EQ(count(b), total - 1);
        auto c = b;
        c = std::move(a);   // assigned from a moved-from one: the same reader still
        EXPECT_TRUE(c == b);
    };
    moved(json::reader(string("[1, 2]")), 4);
    moved(csv::reader(string("x\n1\n2\n")), 3);
    moved(xml::reader(string("<a><b/>t</a>")), 5);
}

TEST(EncodingTokenHandles_Tests, AWriterMovedFromIsTheSameWriter) {
    auto moved = [](auto w, auto& out, const char* text) {
        auto other = std::move(w);
        EXPECT_TRUE(w);
        EXPECT_TRUE(w == other);
        write_one(w);
        EXPECT_TRUE(other.flush());
        EXPECT_EQ(text_of(out), text);
    };
    io::buffer a;
    moved(json::writer{io::writer(a)}, a, "1\n");
    io::buffer b;
    moved(csv::writer{io::writer(b)}, b, "a\n");
    io::buffer c;
    moved(xml::writer{io::writer(c)}, c, "<a/>");
}

// The empty input: no token. A JSON text of no value and a CSV text of no
// record end without an error (the stream of values Go's Decoder reads ends
// there, Go's csv.Reader gives io.EOF); an XML document needs its root
// element (XML 1.0 section 2.1, `document ::= prolog element Misc*`)
TEST(EncodingTokenHandles_Tests, TheEmptyInput) {
    json::reader j(string(""));
    EXPECT_FALSE(j.next());
    EXPECT_FALSE(j.last_error());
    EXPECT_FALSE(j.more());
    csv::reader c(string(""));
    EXPECT_FALSE(c.next());
    EXPECT_FALSE(c.last_error());
    EXPECT_TRUE(c.header().empty());
    xml::reader x(string(""));
    EXPECT_FALSE(x.next());
    EXPECT_TRUE(x.last_error());
    auto y = x;
    EXPECT_EQ(&y.last_error(), &x.last_error());
    // from a stream of no bytes, the same
    io::buffer none;
    EXPECT_FALSE(json::reader{io::reader(none)}.next());
    EXPECT_FALSE(csv::reader{io::reader(none)}.next());
    // a writer of nothing flushes nothing
    io::buffer out;
    EXPECT_TRUE(json::writer{io::writer(out)}.flush());
    EXPECT_TRUE(csv::writer{io::writer(out)}.flush());
    EXPECT_TRUE(xml::writer{io::writer(out)}.flush());
    EXPECT_EQ(text_of(out), "");
}

// One token: a number (RFC 8259), a record of one field (RFC 4180), an
// element without content
TEST(EncodingTokenHandles_Tests, OneToken) {
    json::reader j(string("1"));
    EXPECT_EQ(count(j), 1u);
    EXPECT_FALSE(j.last_error());
    csv::reader c(string("a\n"));
    EXPECT_EQ(count(c), 1u);
    EXPECT_FALSE(c.last_error());
    xml::reader x(string("<a/>"));
    auto n = x.read();
    ASSERT_TRUE(n);
    EXPECT_TRUE(n->is_element());
    EXPECT_FALSE(x.read());
    EXPECT_FALSE(x.last_error());
    auto one = [](auto w, auto& out, const char* text) {
        write_one(w);
        EXPECT_TRUE(w.flush());
        EXPECT_EQ(text_of(out), text);
    };
    io::buffer a;
    one(json::writer{io::writer(a)}, a, one_text<json::writer>());
    io::buffer b;
    one(csv::writer{io::writer(b)}, b, one_text<csv::writer>());
    io::buffer c2;
    one(xml::writer{io::writer(c2)}, c2, one_text<xml::writer>());
}

// A damaged input: the first error kept by the state, seen through every
// copy, and every later read stops on it. "]" with nothing open (RFC 8259);
// a"b, a quote in an unquoted field (RFC 4180 section 2, rule 5); <a></b>,
// an end tag that does not match (XML 1.0 section 3, WFC Element Type Match)
TEST(EncodingTokenHandles_Tests, ADamagedInputsErrorIsKept) {
    auto kept = [](auto r, size_t before) {
        auto copy = r;
        EXPECT_EQ(count(r), before);
        ASSERT_TRUE(r.last_error());
        const auto first = *r.last_error();
        EXPECT_FALSE(copy.next());
        ASSERT_TRUE(copy.last_error());
        EXPECT_EQ(copy.last_error()->code(), first.code());
        EXPECT_EQ(copy.last_error()->offset(), first.offset());
        EXPECT_EQ(&copy.last_error(), &r.last_error());
    };
    kept(json::reader(string("]")), 0);
    kept(csv::reader(string("a\"b\n")), 0);
    kept(xml::reader(string("<a></b>")), 1);
    json::reader j(string("]"));
    (void)j.next();
    EXPECT_EQ(j.last_error()->code(), errc::syntax);
    // a typed read that fails keeps its error the same way
    xml::reader x(string("<p><x>one</x></p>"));
    auto copy = x;
    EXPECT_FALSE(x.read<Pt>());
    ASSERT_TRUE(copy.last_error());
    EXPECT_EQ(copy.last_error()->code(), errc::type_mismatch);
    EXPECT_FALSE(copy.next());
}

TEST(EncodingTokenHandles_Tests, AWritersMistakeIsKept) {
    auto kept = [](auto w) {
        auto copy = w;
        write_wrong(w);
        auto f = copy.flush();
        ASSERT_FALSE(f);
        auto again = w.flush();
        ASSERT_FALSE(again);
        EXPECT_EQ(again.error().code(), f.error().code());
        write_one(w);   // after the mistake nothing is written
        EXPECT_FALSE(w.flush());
    };
    io::buffer a;
    kept(json::writer{io::writer(a)});
    io::buffer b;
    kept(csv::writer{io::writer(b)});
    io::buffer c;
    kept(xml::writer{io::writer(c)});
    EXPECT_EQ(text_of(a) + text_of(b) + text_of(c), "");
}

// --- the collector ---

// A program's stream holds the token reader or writer over it, whose state
// holds the stream: nothing of either is alive after a collection
template<class R>
SGCL_NOINLINE void reader_cycle(const char* text, sgcl::weak_ptr<BackSource<R>>& gone) {
    tracked_ptr<BackSource<R>> src = make_tracked<BackSource<R>>();
    src->text = text;
    R r{io::reader(src)};
    src->back = r;
    EXPECT_TRUE(r.next());
    gone = src;
}

template<class W>
SGCL_NOINLINE void writer_cycle(sgcl::weak_ptr<BackSink<W>>& gone) {
    tracked_ptr<BackSink<W>> sink = make_tracked<BackSink<W>>();
    W w{io::writer(sink)};
    sink->back = w;
    write_one(w);
    EXPECT_TRUE(w.flush());
    EXPECT_FALSE(sink->text.empty());
    gone = sink;
}

template<class T>
void expect_collected(sgcl::weak_ptr<T>& gone) {
    for (int i = 0; i < 3 && !gone.expired(); ++i) {
        collector::clear_stack();
        collector::force_collect(true);
    }
    EXPECT_TRUE(gone.expired());
}

TEST(EncodingTokenHandles_Tests, AStreamHoldingItsReaderIsCollected) {
    sgcl::weak_ptr<BackSource<json::reader>> j;
    off_frame([&] { reader_cycle<json::reader>("[1, 2]", j); });
    expect_collected(j);
    sgcl::weak_ptr<BackSource<csv::reader>> c;
    off_frame([&] { reader_cycle<csv::reader>("a\nb\n", c); });
    expect_collected(c);
    sgcl::weak_ptr<BackSource<xml::reader>> x;
    off_frame([&] { reader_cycle<xml::reader>("<a><b/></a>", x); });
    expect_collected(x);
}

TEST(EncodingTokenHandles_Tests, AStreamHoldingItsWriterIsCollected) {
    sgcl::weak_ptr<BackSink<json::writer>> j;
    off_frame([&] { writer_cycle<json::writer>(j); });
    expect_collected(j);
    sgcl::weak_ptr<BackSink<csv::writer>> c;
    off_frame([&] { writer_cycle<csv::writer>(c); });
    expect_collected(c);
    sgcl::weak_ptr<BackSink<xml::writer>> x;
    off_frame([&] { writer_cycle<xml::writer>(x); });
    expect_collected(x);
}

// A task's form keeps the state, not the handle: the handle gone and a
// collection made before the task starts, the task reads and writes
TEST(EncodingTokenHandles_Tests, ATaskKeepsTheStateWhenTheHandleIsGone) {
    auto next_of = [](auto make) {
        auto t = make().async_next();   // the handle a temporary, gone here
        collector::force_collect(true);
        return bool(t.wait());
    };
    EXPECT_TRUE(next_of([] { return json::reader(string("[1]")); }));
    EXPECT_TRUE(next_of([] { return csv::reader(string("a\n")); }));
    EXPECT_TRUE(next_of([] { return xml::reader(string("<a/>")); }));
    auto typed = json::reader(string(R"({"x": 7})")).async_read<Pt>();
    collector::force_collect(true);
    auto v = typed.wait();
    ASSERT_TRUE(v);
    EXPECT_EQ(v->x, 7);
    auto rows = csv::reader(string("x\n8\n")).async_read<Pt>();
    collector::force_collect(true);
    auto row = rows.wait();
    ASSERT_TRUE(row);
    EXPECT_EQ(row->x, 8);
    auto element = xml::reader(string("<p><x>9</x></p>")).async_read<Pt>();
    collector::force_collect(true);
    auto e = element.wait();
    ASSERT_TRUE(e);
    EXPECT_EQ(e->x, 9);
    auto flushed = [](auto make) {
        auto out = make_tracked<BackSink<json::writer>>();
        tracked_ptr<BackSink<json::writer>> held = std::move(out);
        auto t = [&] {
            auto w = make(io::writer(held));
            write_one(w);
            return w.async_flush();
        }();
        collector::force_collect(true);
        EXPECT_TRUE(t.wait());
        return held->text;
    };
    EXPECT_EQ(flushed([](io::writer o) { return json::writer(o); }), "1\n");
    EXPECT_EQ(flushed([](io::writer o) { return csv::writer(o); }), "a\n");
    EXPECT_EQ(flushed([](io::writer o) { return xml::writer(o); }), "<a/>");
    sgcl::async::scheduler::stop();
}

namespace {
    // A stream that keeps only its last write, on the ordinary allocator, so
    // that the counted bytes a test reads are the writer's alone
    struct LastWrite {
        using families = sgcl::families<io::family::writer>;

        std::string last;

        expected<size_t, io::error> write(span<const byte> in) {
            last.assign(reinterpret_cast<const char*>(in.data()), in.size());
            return in.size();
        }
    };
}

// csv::stringify gathers its text in a writer and copies it out; the
// writer's block (CsvWriterCore::text, counted plain memory since DESIGN
// 1418) is given back as soon as it is copied (DESIGN 879), so the count is
// back where it was when stringify returns, with no collection between: 10
// 000 records of 101 characters, a block of 1 MiB or more while they are
// gathered, against 4 KiB. A block left to the writer's state until its
// sweep kept the count up by the whole block
TEST(EncodingTokenHandles_Tests, ACsvStringifyGivesItsTextBackAtOnce) {
    sgcl::vector<sgcl::vector<string>> rows;
    const string field(std::string(100, 'x'));
    for (size_t i = 0; i < 10000; ++i) {
        rows.push_back({field});
    }
    const size_t before = counted_plain_bytes();
    auto r = csv::stringify(rows);
    const size_t after = counted_plain_bytes();
    ASSERT_TRUE(r);
    EXPECT_EQ(r->size(), size_t(10000 * 101));
    EXPECT_LT(after, before + 4096);
}

// The names of a tag of many attributes, attribute_0 onwards
namespace {
    struct ManyAttributes {
        sgcl::vector<string> names;
        size_t writers;
    };

    ManyAttributes attributes_of(size_t writers, size_t attributes) {
        ManyAttributes g{{}, writers};
        for (size_t k = 0; k < attributes; ++k) {
            g.names.push_back(string("attribute_" + std::to_string(k)));
        }
        return g;
    }
}

// The index of a tag of many attributes finds every name twice over and
// none it was not given: past 16 a duplicate is refused wherever it stands,
// held by the tree or written by the program
TEST(EncodingTokenHandles_Tests, AnXmlWritersTagOfManyAttributesRefusesADuplicate) {
    for (size_t count : {size_t(15), size_t(16), size_t(17), size_t(33), size_t(1000)}) {
        for (size_t again : {size_t(0), count / 2, count - 1}) {
            auto g = attributes_of(1, count);
            io::buffer out;
            xml::writer w{io::writer(out)};
            w.start(string("e"));
            for (size_t k = 0; k < count; ++k) {
                w.attribute(g.names[k], string("v"));
            }
            EXPECT_FALSE(w.last_error()) << count;
            w.attribute(g.names[again], string("v"));
            ASSERT_TRUE(w.last_error()) << count << " " << again;
            EXPECT_EQ(w.last_error()->code(), encoding::errc::duplicate_key);
        }
    }
    // a new tag starts with no names: the same names again, and then other
    // names, of other lengths, in a tag that is not the first, where a
    // duplicate past 16 is still found (and a name of the tag before is not
    // one)
    auto g = attributes_of(1, 40);
    io::buffer out;
    xml::writer w{io::writer(out)};
    w.start(string("r"));
    for (size_t t = 0; t < 2; ++t) {
        w.start(string("e"));
        for (size_t k = 0; k < g.names.size(); ++k) {
            w.attribute(g.names[k], string("v"));
        }
        w.end();
    }
    w.start(string("f"));
    for (size_t k = 0; k < g.names.size(); ++k) {
        w.attribute(string("b" + std::to_string(k)), string("v"));
    }
    w.end();
    w.end();
    EXPECT_FALSE(w.last_error());
    ASSERT_TRUE(w.flush());
    {
        xml::writer d{io::writer(io::discard)};
        d.start(string("r"));
        d.start(string("e"));
        for (size_t k = 0; k < g.names.size(); ++k) {
            d.attribute(g.names[k], string("v"));
        }
        d.end();
        d.start(string("f"));
        for (size_t k = 0; k < g.names.size(); ++k) {
            d.attribute(string("b" + std::to_string(k)), string("v"));
        }
        EXPECT_FALSE(d.last_error());
        d.attribute(string("b20"), string("v"));
        ASSERT_TRUE(d.last_error());
        EXPECT_EQ(d.last_error()->code(), encoding::errc::duplicate_key);
    }
    // and the tree's attributes, whose names the tree holds (to_string and a
    // writer's node() keep views of them): the same text, no duplicate seen
    const std::string text = text_of(out);
    auto doc = xml::parse(string(text));
    ASSERT_TRUE(doc);
    EXPECT_EQ(std::string(doc->to_string().as_string_view()), text);
    io::buffer again;
    xml::writer n{io::writer(again)};
    n.node(*doc);
    EXPECT_FALSE(n.last_error());
    ASSERT_TRUE(n.flush());
    EXPECT_EQ(text_of(again), text);
}

// What a writer the program holds keeps after a flush (DESIGN 561 (2), 879):
// the text gives its room past an io block (8 KiB) back, and so do the
// levels, the names of the open elements and a closed tag's attributes and
// their index — a writer that once wrote a tag of 10 000 attributes or a
// value 100 000 levels deep keeps no more than a few io blocks of it, the
// counted plain bytes held after the flush against those before the writing
// (the blocks are counted plain memory since DESIGN 1418; managed before
// it, read then as the managed bytes live after a waited collection). At
// f923d6e62 these blocks kept their room for the writer's life, and the
// test failed there (the figures in that package's progress file)
TEST(EncodingTokenHandles_Tests, AFlushGivesBackTheRoomOfTheLevelsAndTheAttributes) {
    const size_t bound = size_t(64) << 10;
    auto g = attributes_of(1, 10000);
    // the writing in frames of their own, the count from this one, which
    // never touched the blocks (RULES §7: a stale word here would keep one)
    {
        const size_t before = counted_plain_bytes();
        sgcl::tracked_ptr<LastWrite> out = make_tracked<LastWrite>();
        xml::writer w{io::writer(out)};
        bool flushed = false;
        off_frame([&] {
            w.start(string("e"));
            for (const string& name : g.names) {
                w.attribute(name, string("v"));
            }
            w.end();
            flushed = w.flush().has_value();
        });
        ASSERT_TRUE(flushed);
        EXPECT_LT(counted_plain_bytes(), before + bound) << "xml: a tag of 10 000 attributes";
        off_frame([&] {   // and it writes on
            w.start(string("f")).attribute(g.names[0], string("v")).end();
            flushed = w.flush().has_value();
        });
        ASSERT_TRUE(flushed);
        EXPECT_EQ(out->last, "<f attribute_0=\"v\"/>");
    }
    {
        const size_t before = counted_plain_bytes();
        sgcl::tracked_ptr<LastWrite> out = make_tracked<LastWrite>();
        json::writer w{io::writer(out)};
        bool flushed = false;
        off_frame([&] {
            for (size_t k = 0; k < 100000; ++k) {
                w.begin_array();
            }
            for (size_t k = 0; k < 100000; ++k) {
                w.end_array();
            }
            flushed = w.flush().has_value();
        });
        ASSERT_TRUE(flushed);
        EXPECT_LT(counted_plain_bytes(), before + bound) << "json: 100 000 levels";
        off_frame([&] {
            w.begin_array().value(1).end_array();
            flushed = w.flush().has_value();
        });
        ASSERT_TRUE(flushed);
        EXPECT_EQ(out->last, "[1]\n");
    }
}

// The room given back at a flush keeps what is open: 20 000 elements of
// names of 100 characters each its own (and 20 000 json levels), 19 990
// closed, a flush, then the last ten closed — each end tag names its own
// element, and the text is the whole document
TEST(EncodingTokenHandles_Tests, AFlushThatGivesBackRoomKeepsWhatIsOpen) {
    const size_t n = 20000, left = 10;
    sgcl::vector<string> names;
    for (size_t k = 0; k < n; ++k) {
        names.push_back(string("e" + std::to_string(k) + "_" + std::string(100, 'n')));   // a name starts with a letter
    }
    io::buffer out;
    xml::writer w{io::writer(out)};
    std::string expected;
    for (size_t k = 0; k < n; ++k) {
        w.start(names[k]);
        expected += "<" + std::string(names[k].as_string_view()) + ">";
    }
    for (size_t k = n; k-- > left;) {
        w.end();
        if (k == n - 1) {
            expected.back() = '/';   // the innermost element is empty: <name/>
            expected += ">";
        } else {
            expected += "</" + std::string(names[k].as_string_view()) + ">";
        }
    }
    auto flushed = w.flush();
    ASSERT_TRUE(flushed) << flushed.error().message();
    EXPECT_EQ(w.depth(), left);
    for (size_t k = left; k-- > 0;) {
        w.end();
        expected += "</" + std::string(names[k].as_string_view()) + ">";
    }
    ASSERT_TRUE(w.flush());
    EXPECT_FALSE(w.last_error());
    EXPECT_TRUE(text_of(out) == expected);
    io::buffer jout;
    json::writer j{io::writer(jout)};
    for (size_t k = 0; k < n; ++k) {
        j.begin_object().key(string("k")).begin_array();
    }
    for (size_t k = n; k > left; --k) {
        j.end_array().end_object();
    }
    ASSERT_TRUE(j.flush());
    for (size_t k = left; k > 0; --k) {
        j.end_array().end_object();
    }
    ASSERT_TRUE(j.flush());
    std::string jexpected;
    for (size_t k = 0; k < n; ++k) {
        jexpected += "{\"k\":[";
    }
    for (size_t k = 0; k < n; ++k) {
        jexpected += "]}";
    }
    EXPECT_TRUE(text_of(jout) == jexpected + "\n");
}

namespace {
    // A stream whose task write copies what it is given, says it began and
    // waits at a gate before it ends: a write of the program's comes between
    // a flush's start and its end, ordered by the two events, no race
    struct GatedWriter {
    public:
        using families = sgcl::families<io::family::writer>;

        sgcl::async::event began;
        sgcl::async::event gate;
        std::string got;      // the bytes written, in order
        size_t writes = 0;    // the task writes begun
        bool fail = false;    // the task write fails at the gate, writing nothing

        expected<size_t, io::error> write(span<const byte> d) {
            got.append(reinterpret_cast<const char*>(d.data()), d.size());
            return d.size();
        }

        sgcl::async::task<expected<size_t, io::error>> async_write(slice<const byte> d) {
            std::string piece(reinterpret_cast<const char*>(d.data()), d.size());
            ++writes;
            began.set();
            co_await gate;
            if (fail) {
                co_return sgcl::unexpected(io::error(std::make_error_code(std::errc::broken_pipe), "write", "gated"));
            }
            got += piece;
            co_return d.size();
        }
    };

    // The writer W of `kind` over a gated stream: a first piece, a flush
    // started in a task of its own that waits at the gate, a second piece
    // written then, the gate opened, the flush awaited, the rest and a flush
    sgcl::async::task<std::string> written_across_a_flush(int kind) {
        sgcl::tracked_ptr<GatedWriter> out = make_tracked<GatedWriter>();
        if (kind == 0) {
            json::writer w{io::writer(out)};
            w.begin_array().value(1);
            auto t = sgcl::async::spawn(w.async_flush());
            co_await out->began;
            w.value(2);
            out->gate.set();
            auto flushed = co_await t;
            EXPECT_TRUE(flushed);
            w.end_array();
            EXPECT_TRUE(w.flush());
        } else if (kind == 1) {
            csv::writer w{io::writer(out)};
            w.write({string("1")});
            auto t = sgcl::async::spawn(w.async_flush());
            co_await out->began;
            w.write({string("2")});
            out->gate.set();
            auto flushed = co_await t;
            EXPECT_TRUE(flushed);
            EXPECT_TRUE(w.flush());
        } else {
            xml::writer w{io::writer(out)};
            w.start(string("r")).text(string("a"));
            auto t = sgcl::async::spawn(w.async_flush());
            co_await out->began;
            w.text(string("b"));
            out->gate.set();
            auto flushed = co_await t;
            EXPECT_TRUE(flushed);
            w.end();
            EXPECT_TRUE(w.flush());
        }
        co_return out->got;
    }
}

// Text written while a task's flush is in flight — after the flush copied
// what it hands the stream, before its write ends — is kept for the next
// flush: the flush lets go of what it wrote, not of the text (DESIGN 879,
// review 870 F7). At f923d6e62 each writer's flush emptied its text at the
// write's end, and the second piece was lost: "[1]\n", "1\n", "<r>a</r>"
TEST(EncodingTokenHandles_Tests, TextWrittenWhileAnAsyncFlushRunsIsKept) {
    EXPECT_EQ(sgcl::async::spawn(written_across_a_flush(0)).wait(), "[1,2]\n");
    EXPECT_EQ(sgcl::async::spawn(written_across_a_flush(1)).wait(), "1\n2\n");
    EXPECT_EQ(sgcl::async::spawn(written_across_a_flush(2)).wait(), "<r>ab</r>");
}

namespace {
    // The writer of `kind` (0 json, 1 csv, 2 xml) over a gated stream, its
    // pieces 1, 2, 3 written one at a time: "[1", ",2", ",3" and "]\n";
    // "1\n", "2\n", "3\n"; "<r>1", "2", "3" and "</r>"
    class GatedWriting {
    public:
        explicit GatedWriting(int kind)
        : out(make_tracked<GatedWriter>())
        , _kind(kind) {
            if (kind == 0) {
                _json = json::writer{io::writer(out)};
                _json.begin_array();
            } else if (kind == 1) {
                _csv = csv::writer{io::writer(out)};
            } else {
                _xml = xml::writer{io::writer(out)};
                _xml.start(string("r"));
            }
        }

        void piece(int n) {
            const string digit(std::to_string(n));
            if (_kind == 0) {
                _json.value(n);
            } else if (_kind == 1) {
                _csv.write({digit});
            } else {
                _xml.text(digit);
            }
        }

        void end() {
            if (_kind == 0) {
                _json.end_array();
            } else if (_kind == 2) {
                _xml.end();
            }
        }

        expected<void, io::error> flush() {
            return _kind == 0 ? _json.flush() : _kind == 1 ? _csv.flush() : _xml.flush();
        }

        sgcl::async::task<expected<void, io::error>> async_flush() {
            return _kind == 0 ? _json.async_flush() : _kind == 1 ? _csv.async_flush() : _xml.async_flush();
        }

        // The text of the three pieces and the end, each once, in order
        std::string whole() const {
            return _kind == 0 ? "[1,2,3]\n" : _kind == 1 ? "1\n2\n3\n" : "<r>123</r>";
        }

        sgcl::tracked_ptr<GatedWriter> out;

    private:
        int _kind;
        json::writer _json;
        csv::writer _csv;
        xml::writer _xml;
    };

    // The executor's passes until nothing is queued: every task on it run
    // to where it waits for something outside it (a gate, a turn)
    void drain(sgcl::async::executor& ex) {
        while (ex.poll() != 0) {
        }
    }

    sgcl::async::task<void> until_set(sgcl::async::event e) {
        co_await e;
    }

    // Opens the gate when the flush called beside it has returned, or 100 ms
    // after it was called. A flush that waits for the write in flight cannot
    // return before the gate opens, so its gate opens at the 100 ms, while it
    // waits (the flush reaches its wait in far less; a run where it came
    // later still checks the same text); a flush that does not wait (the old
    // code) returns at once and its gate opens after it, so its second
    // sending is certain. No assertion depends on the time
    sgcl::async::task<void> open_gate(sgcl::tracked_ptr<GatedWriter> out, sgcl::async::event returned) {
        (void)co_await sgcl::async::with_timeout(until_set(returned), std::chrono::milliseconds(100));
        out->gate.set();
    }
}

// One flush at a time, in order (DESIGN 879, review of 879 finding 1): a
// flush on a thread that finds a task's write in flight waits for it to end
// and then sends what gathered since it; each piece reaches the stream once,
// in order. At 521b1421b the flush did not wait and sent the staged text
// again, before the task's write: "[1,2[1,3]\n", "1\n2\n1\n3\n",
// "<r>12<r>13</r>" here (the review's probe wrote its third piece before the
// task's write ended, and the task's flush, letting go of as many characters
// as it had staged, lost it too: "[1,2[1]")
TEST(EncodingTokenHandles_Tests, AFlushWhileATasksWriteIsInFlightWaitsForIt) {
    for (int kind : {0, 1, 2}) {
        GatedWriting w(kind);
        w.piece(1);
        auto task = sgcl::async::spawn(w.async_flush());
        w.out->began.wait();
        w.piece(2);
        sgcl::async::event returned;
        auto opener = sgcl::async::spawn(open_gate(w.out, returned));
        auto sent = w.flush();
        returned.set();
        auto flushed = task.wait();
        w.piece(3);
        w.end();
        auto last = w.flush();
        opener.wait();
        EXPECT_TRUE(sent) << kind;
        EXPECT_TRUE(flushed) << kind;
        EXPECT_TRUE(last) << kind;
        EXPECT_EQ(w.out->got, w.whole()) << kind;
        EXPECT_EQ(w.out->writes, size_t(1)) << kind;
    }
}

// The same for two tasks' flushes, on an executor this thread runs until
// nothing is queued, so that the order is the test's: the second flush, begun while
// the first one's write waits at the gate, writes nothing until that write
// ends, then sends what gathered since it, the third piece written while it
// waited included. At 521b1421b the second flush's write began at once with
// the first one's text again (2 writes begun), and each flush then let go of
// what it had staged: "[1[1,2]\n", "1\n1\n2\n", "<r>1<r>12</r>"
TEST(EncodingTokenHandles_Tests, ATasksFlushWhileAnotherTasksWriteIsInFlightWaitsForIt) {
    for (int kind : {0, 1, 2}) {
        sgcl::async::executor ex;
        GatedWriting w(kind);
        w.piece(1);
        auto first = ex.spawn(w.async_flush());
        drain(ex);   // the first flush to the gate: its write in flight
        ASSERT_TRUE(w.out->began.is_set()) << kind;
        w.piece(2);
        auto second = ex.spawn(w.async_flush());
        drain(ex);   // the second one finds the write in flight and waits
        EXPECT_EQ(w.out->writes, size_t(1)) << kind;
        w.piece(3);
        w.out->gate.set();
        ex.run_until(second);
        EXPECT_TRUE(first.wait()) << kind;
        EXPECT_TRUE(second.wait()) << kind;
        EXPECT_EQ(w.out->writes, size_t(2)) << kind;
        w.end();
        EXPECT_TRUE(w.flush()) << kind;
        EXPECT_EQ(w.out->got, w.whole()) << kind;
    }
}

// A flush that waits for a write that fails returns that write's error and
// sends nothing; the stream gets nothing more, from a later flush either:
// a task's flush waiting on an executor, and a flush on a thread (its gate
// opened as open_gate says). At 521b1421b the task's flush began a write of
// its own beside the failing one (2 writes begun), and the flush on a thread
// wrote the text and answered success
TEST(EncodingTokenHandles_Tests, AFlushWaitingForAFailedWriteReturnsItsError) {
    for (int kind : {0, 1, 2}) {
        sgcl::async::executor ex;
        GatedWriting w(kind);
        w.out->fail = true;
        w.piece(1);
        auto first = ex.spawn(w.async_flush());
        drain(ex);
        ASSERT_TRUE(w.out->began.is_set()) << kind;
        w.piece(2);
        auto second = ex.spawn(w.async_flush());
        drain(ex);
        w.out->gate.set();
        ex.run_until(second);
        auto failed = first.wait();
        auto waited = second.wait();
        ASSERT_FALSE(failed) << kind;
        ASSERT_FALSE(waited) << kind;
        EXPECT_EQ(waited.error().code(), failed.error().code()) << kind;
        EXPECT_EQ(waited.error().message(), failed.error().message()) << kind;
        w.piece(3);
        auto later = w.flush();
        ASSERT_FALSE(later) << kind;
        EXPECT_EQ(later.error().message(), failed.error().message()) << kind;
        EXPECT_EQ(w.out->writes, size_t(1)) << kind;
        EXPECT_EQ(w.out->got, "") << kind;
    }
    for (int kind : {0, 1, 2}) {
        GatedWriting w(kind);
        w.out->fail = true;
        w.piece(1);
        auto task = sgcl::async::spawn(w.async_flush());
        w.out->began.wait();
        w.piece(2);
        sgcl::async::event returned;
        auto opener = sgcl::async::spawn(open_gate(w.out, returned));
        auto sent = w.flush();
        returned.set();
        auto failed = task.wait();
        opener.wait();
        ASSERT_FALSE(failed) << kind;
        ASSERT_FALSE(sent) << kind;
        EXPECT_EQ(sent.error().message(), failed.error().message()) << kind;
        EXPECT_EQ(w.out->writes, size_t(1)) << kind;
        EXPECT_EQ(w.out->got, "") << kind;
    }
}

// xml::to_string keeps its writing on its stack, and the first open
// elements and attributes inline in it, a held name's address in each (a
// tree's names); when the writing ends, those words are zeroed, so that the
// dead frame keeps no address into the tree for the collector's scan (RULES
// 3.5, review 870 rv4 R4-2). The writing made in a buffer of the test's,
// held names given, ended; the buffer holds no word of their addresses after
// its destruction. At f923d6e62 it held them (the test fails there)
TEST(EncodingTokenHandles_Tests, AWritingOnTheStackLeavesNoAddressOfItsNames) {
    static const char element[] = "element";
    static const char attribute[] = "attribute";
    alignas(encoding::detail::XmlOut) unsigned char room[sizeof(encoding::detail::XmlOut)];
    auto* out = ::new (static_cast<void*>(room)) encoding::detail::XmlOut(0);
    out->start(std::string_view(element), true);
    out->attribute(std::string_view(attribute), std::string_view("v"), true);
    out->end();
    EXPECT_FALSE(out->failure);
    out->~XmlOut();
    size_t found = 0;
    for (size_t at = 0; at + sizeof(uintptr_t) <= sizeof(room); at += sizeof(uintptr_t)) {
        uintptr_t word = 0;
        std::memcpy(&word, room + at, sizeof word);
        found += word == reinterpret_cast<uintptr_t>(element) || word == reinterpret_cast<uintptr_t>(attribute);
    }
    EXPECT_EQ(found, size_t(0));
}
