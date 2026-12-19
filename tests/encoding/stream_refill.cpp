//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The refill of encoding's stream readers (DESIGN 836): over a source with
// async_read alone, whose synchronous read is io's bounce (a managed block
// of the request's size for every read), the json, csv and xml readers, the
// codecs' and quoted-printable's decoders and the bounded reads of vCard
// read through the source's async_read on their own block: no block of the
// bounce a piece (the review of 831, rv2 finding 2: a json string token of
// 64 MB in 1 KB pieces took 1353 ms and 445 MB, x8.5 the time for x4 the
// stream). And a JSONC or JSON5 stream is read whole in time linear in it
// (rv2 finding 3: the room of the read value-filled to its capacity at every
// read, x16 for x4).
#include <tests/encoding/common.h>
#include <tests/encoding/document_values.h>
#include <tests/common/memory_meter.h>

#include <cstdint>
#include <cstdio>
#include <ctime>
#include <string>

using namespace sgcl::encoding;
using namespace enc_test;

namespace {
    // A source with the asynchronous half alone, its bytes in pieces of at
    // most `piece`. It counts the reads and the times the block it is
    // given changes: a new owner, which the bounce makes for every read.
    // The last owner is kept, so that a new block never takes its address
    struct AsyncOnlySource {
        using families = sgcl::families<io::family::reader>;

        std::string data;
        size_t piece = 1024;
        size_t pos = 0;
        size_t reads = 0;
        size_t owner_changes = 0;
        size_t fail_at = SIZE_MAX;   // a read at this offset or past it fails
        sgcl::tracked_ptr<const void> last;

        sgcl::async::task<sgcl::expected<size_t, io::error>> async_read(sgcl::slice<byte> out) {
            ++reads;
            if (out.owner().get() != last.get()) {
                ++owner_changes;
                last = out.owner();
            }
            if (pos >= fail_at) {
                co_return sgcl::unexpected(io::error(std::make_error_code(std::errc::io_error), "read", "async-only"));
            }
            size_t k = std::min({out.size(), piece, data.size() - pos, fail_at - pos});
            if (k) {
                std::memcpy(out.data(), data.data() + pos, k);
            }
            pos += k;
            co_return k;
        }
    };

    static_assert(sgcl::req::declares<AsyncOnlySource, io::family::reader>);

    sgcl::tracked_ptr<AsyncOnlySource> async_only(std::string data, size_t piece = 1024) {
        auto s = make_tracked<AsyncOnlySource>();
        s->data = std::move(data);
        s->piece = piece;
        return sgcl::tracked_ptr<AsyncOnlySource>(std::move(s));
    }

    std::string json_string_token(size_t n) {
        std::string s = "\"";
        s.append(n, 'a');
        s += '"';
        return s;
    }

    std::string json_small_tokens(size_t n) {
        std::string s = "[";
        while (s.size() < n) {
            s += "1,";
        }
        s += "1]";
        return s;
    }

    // One string token read through a json::reader of the stream: its length
    size_t json_token_length(const sgcl::tracked_ptr<AsyncOnlySource>& src) {
        json::reader r{io::reader(src)};
        auto t = r.next();
        return t ? t->text().size() : 0;
    }

    size_t json_tokens(const sgcl::tracked_ptr<AsyncOnlySource>& src) {
        json::reader r{io::reader(src)};
        size_t n = 0;
        while (r.next()) {
            ++n;
        }
        return r.last_error() ? 0 : n;
    }

    // The CPU time of this thread, in seconds
    double thread_seconds() {
        timespec t {};
        clock_gettime(CLOCK_THREAD_CPUTIME_ID, &t);
        return double(t.tv_sec) + double(t.tv_nsec) * 1e-9;
    }

    std::string jsonc_with_comments(size_t n) {
        std::string s = "[\n";
        while (s.size() < n) {
            s += "  1, // a comment on the line\n";
        }
        s += "  1\n]\n";
        return s;
    }

    // A JSONC stream of n bytes read in 1 KB pieces from a synchronous
    // source, the elements counted
    size_t jsonc_elements(const std::string& text) {
        json::options o;
        o.comments = true;
        json::reader r{io::reader(make_tracked<dribble>(text, 1024)), o};
        size_t n = 0;
        while (r.next()) {
            ++n;
        }
        return r.last_error() ? 0 : n;
    }
}

// A string token of 1 MB and of 4 MB in 1 KB pieces: the reader's block
// grows by doubling (8 and 10 owners), where the bounce made a new block
// for every read (1026 and 4098 owners on cb6e0d9e0)
TEST(StreamRefill_Tests, AJsonTokenOverAnAsyncOnlySourceTakesNoBlockAPiece) {
    for (size_t n : {size_t(1) << 20, size_t(4) << 20}) {
        auto src = async_only(json_string_token(n));
        EXPECT_EQ(json_token_length(src), n);
        EXPECT_GE(src->reads, n / 1024);
        EXPECT_LE(src->owner_changes, 24u) << n << ": " << src->reads << " reads";
        RecordProperty("owners_" + std::to_string(n), int(src->owner_changes));
    }
}

TEST(StreamRefill_Tests, ManySmallJsonTokensOverAnAsyncOnlySourceTakeNoBlockAPiece) {
    // 1 owner (1026 on cb6e0d9e0)
    auto src = async_only(json_small_tokens(size_t(1) << 20));
    EXPECT_GT(json_tokens(src), 500000u);
    EXPECT_LE(src->owner_changes, 8u) << src->reads << " reads";
    RecordProperty("owners", int(src->owner_changes));
}

// The same for the csv reader (a field of 4 MB: 1 owner), the xml reader
// (a text of 4 MB: 11), a base64 decoder and a quoted-printable decoder
// (their blocks of a fixed size: one owner), and vCard's bounded read of
// the whole stream (the task's form: one copy block); on cb6e0d9e0 each
// took a block a read (4097 or 4098 owners)
TEST(StreamRefill_Tests, TheOtherStreamReadersOverAnAsyncOnlySourceTakeNoBlockAPiece) {
    const size_t n = size_t(4) << 20;
    {
        auto src = async_only(std::string(n, 'c') + "\n");
        csv::reader r{io::reader(src)};
        auto row = r.next();
        ASSERT_TRUE(row.has_value());
        EXPECT_EQ((*row)[0].size(), n);
        EXPECT_LE(src->owner_changes, 24u) << "csv: " << src->reads << " reads";
        RecordProperty("owners_csv", int(src->owner_changes));
    }
    {
        auto src = async_only("<a>" + std::string(n, 'x') + "</a>");
        xml::reader r{io::reader(src)};
        size_t text = 0;
        while (auto t = r.next()) {
            text += t->type() == xml::token::kind::text ? t->text().size() : 0;
        }
        EXPECT_FALSE(r.last_error());
        EXPECT_EQ(text, n);
        EXPECT_LE(src->owner_changes, 24u) << "xml: " << src->reads << " reads";
        RecordProperty("owners_xml", int(src->owner_changes));
    }
    {
        auto src = async_only(std::string(n, 'A'));
        auto dec = base64::standard.decoder_from(io::reader(src));
        auto all = dec.read_all();
        ASSERT_TRUE(all.has_value());
        EXPECT_EQ(all->size(), n / 4 * 3);
        EXPECT_EQ(src->owner_changes, 1u) << "base64: " << src->reads << " reads";
    }
    {
        auto src = async_only(std::string(n, 'q'));
        auto dec = quoted_printable::standard.decoder_from(io::reader(src));
        auto all = dec.read_all();
        ASSERT_TRUE(all.has_value());
        EXPECT_EQ(all->size(), n);
        EXPECT_EQ(src->owner_changes, 1u) << "quoted-printable: " << src->reads << " reads";
    }
    {
        std::string card = "BEGIN:VCARD\r\nVERSION:4.0\r\nFN:" + std::string(n, 'v') + "\r\nEND:VCARD\r\n";
        auto src = async_only(card);
        auto v = vcard::parse(io::reader(src));
        ASSERT_TRUE(v.has_value()) << v.error().message();
        EXPECT_EQ(src->owner_changes, 1u) << "vcard: " << src->reads << " reads";
    }
}

// The validation of a stream over an async-only source (DESIGN 836): the
// position tap between the xml reader and the source answers the bounce
// question with its source's answer and forwards async_read, so that the
// reader's refill is the source's async_read on the reader's own buffer,
// the positions fed on the pool's side. A document of 2.7 MB in 1 KB
// pieces: 1 owner (2627 on cb6e0d9e0, a bounce block a read). Its one
// violation, the text of the last <b>, stands on line 200002 (line 1 is
// <a>, lines 2 to 200001 the valid elements): its line and column are
// those of the same bytes validated from a synchronous source in 1 KB
// pieces and as one text
TEST(StreamRefill_Tests, AValidationOverAnAsyncOnlySourceTakesNoBlockAPiece) {
    auto schema = xml_schema::parse(sgcl::string("<xs:schema xmlns:xs=\"http://www.w3.org/2001/XMLSchema\">"
                                                 "<xs:element name=\"a\"><xs:complexType><xs:sequence>"
                                                 "<xs:element name=\"b\" type=\"xs:int\" maxOccurs=\"unbounded\"/>"
                                                 "</xs:sequence></xs:complexType></xs:element></xs:schema>"));
    ASSERT_TRUE(schema.has_value()) << schema.error().message();
    std::string doc = "<a>\n";
    for (int i = 0; i < 200000; ++i) {
        doc += "<b>" + std::to_string(i) + "</b>\n";
    }
    doc += "<b>x</b>\n</a>\n";
    ASSERT_GT(doc.size(), size_t(2600) << 10);
    auto src = async_only(doc);
    auto over_async = schema->validate(io::reader(src));
    auto over_sync = schema->validate(io::reader(make_tracked<dribble>(doc, 1024)));
    auto over_text = schema->validate(sgcl::string(doc));
    ASSERT_FALSE(over_async);
    ASSERT_FALSE(over_sync);
    ASSERT_FALSE(over_text);
    ASSERT_EQ(over_async.error().size(), 1u);
    ASSERT_EQ(over_sync.error().size(), 1u);
    ASSERT_EQ(over_text.error().size(), 1u);
    const auto& a = over_async.error()[0];
    EXPECT_EQ(a.line, 200002u);    // "<a>" is line 1, the 200000 good items lines 2 to 200001
    EXPECT_EQ(a.column, 1u);       // "<b>x</b>" opens its line: a violation stands at its element's '<' (the page's 2:25; XmlSchema.MaxViolationsAndPositions' 6)
    EXPECT_EQ(a.line, over_sync.error()[0].line);
    EXPECT_EQ(a.column, over_sync.error()[0].column);
    EXPECT_EQ(a.line, over_text.error()[0].line);
    EXPECT_EQ(a.column, over_text.error()[0].column);
    EXPECT_EQ(a.path, over_sync.error()[0].path);
    EXPECT_EQ(src->pos, doc.size());
    EXPECT_GE(src->reads, doc.size() / 1024);
    EXPECT_LE(src->owner_changes, 24u) << "validate: " << src->reads << " reads";
    RecordProperty("owners_validate", int(src->owner_changes));
}

// A CBOR or MessagePack document of n small items, one to two bytes each:
// an array of a 2-byte count (CBOR 0x99, MessagePack array 16) of 0, the
// text "a", an empty array and an empty map in turn
std::string small_items(size_t n, bool mp) {
    std::string s;
    s += char(mp ? 0xdc : 0x99);
    s += char((n >> 8) & 0xff);
    s += char(n & 0xff);
    static const char* const cbor_items[] = {"\x00", "\x61" "a", "\x80", "\xa0"};
    static const char* const mp_items[] = {"\x00", "\xa1" "a", "\x90", "\x80"};
    for (size_t i = 0; i < n; ++i) {
        const char* item = (mp ? mp_items : cbor_items)[i % 4];
        s.append(item, i % 4 == 0 ? 1 : std::strlen(item));
    }
    return s;
}

// The item's parse from the stream and from its bytes, one format
sgcl::expected<cbor, encoding::error> parse_stream(const io::reader& in, bool mp, const cbor::options& o = cbor::options()) {
    if (mp) {
        auto v = msgpack::parse(in, o);
        return v ? sgcl::expected<cbor, encoding::error>(std::move(*v)) : sgcl::unexpected(v.error());
    }
    auto v = cbor::parse(in, o);
    return v ? sgcl::expected<cbor, encoding::error>(std::move(*v)) : sgcl::unexpected(v.error());
}

sgcl::expected<cbor, encoding::error> parse_bytes(const std::string& s, bool mp) {
    const sgcl::span<const byte> b(reinterpret_cast<const byte*>(s.data()), s.size());
    if (mp) {
        auto v = msgpack::parse(b);
        return v ? sgcl::expected<cbor, encoding::error>(std::move(*v)) : sgcl::unexpected(v.error());
    }
    auto v = cbor::parse(b);
    return v ? sgcl::expected<cbor, encoding::error>(std::move(*v)) : sgcl::unexpected(v.error());
}

// cbor::parse and msgpack::parse of a stream over an async-only source
// (DESIGN 869): the item read by the task's form once, waited for, its
// reads into the item's own buffer, which grows by doubling. A document of
// 20 000 small items in 1 KB pieces: 11 owners for CBOR and for
// MessagePack, the item's buffer as it grew; read straight, through a
// limit_reader (the wrapper's answer for its source) and through a
// buffered_reader (which refills its own block: 1 owner). On c71907527
// each read of a head or of a short string was io's bounce, a block of 8 KB
// or more a read: 25 002 owners
TEST(StreamRefill_Tests, ManySmallCborAndMsgpackItemsOverAnAsyncOnlySourceTakeNoBlockAnItem) {
    const size_t n = 20000;
    for (bool mp : {false, true}) {
        const std::string doc = small_items(n, mp) + std::string(1, '\x07');   // an item after it, not read
        auto whole = parse_bytes(doc.substr(0, doc.size() - 1), mp);
        ASSERT_TRUE(whole.has_value());
        ASSERT_EQ(whole->size(), n);
        auto src = async_only(doc);
        auto v = parse_stream(io::reader(src), mp);
        ASSERT_TRUE(v.has_value()) << v.error().message();
        EXPECT_EQ(*v, *whole);
        EXPECT_EQ(src->pos, doc.size() - 1) << mp;   // no byte past the item
        EXPECT_GE(src->reads, n);
        EXPECT_LE(src->owner_changes, 24u) << mp << ": " << src->reads << " reads";
        RecordProperty(mp ? "owners_msgpack" : "owners_cbor", int(src->owner_changes));
        auto next = parse_stream(io::reader(src), mp);
        ASSERT_TRUE(next.has_value());
        EXPECT_EQ(*exact_int(*next), 7);
        auto limited = async_only(doc);
        auto l = parse_stream(io::reader(io::limit_reader(io::reader(limited), doc.size())), mp);
        ASSERT_TRUE(l.has_value()) << l.error().message();
        EXPECT_EQ(*l, *whole);
        EXPECT_EQ(limited->pos, doc.size() - 1);
        EXPECT_LE(limited->owner_changes, 24u) << mp << ": " << limited->reads << " reads";
        auto buffered = async_only(doc);
        auto b = parse_stream(io::reader(io::buffered_reader(io::reader(buffered))), mp);
        ASSERT_TRUE(b.has_value()) << b.error().message();
        EXPECT_EQ(*b, *whole);
        EXPECT_LE(buffered->owner_changes, 2u) << mp << ": " << buffered->reads << " reads";
    }
}

// The parse over an async-only source at its edges, each answer that of
// the same bytes over a synchronous source in the same pieces: an empty
// stream (unexpected_end at 0), one item and the next, items split across
// pieces of 1 and 3 bytes, a stream that ends inside an item
// (unexpected_end) or fails (errc::io, the bytes before it read), an item
// past max_size (limit_exceeded, nothing past the limit read), a long
// string read in pieces as it comes
TEST(StreamRefill_Tests, CborAndMsgpackItemsOverAnAsyncOnlySourceAtTheirEdges) {
    auto same = [](const std::string& doc, size_t piece, bool mp, const cbor::options& o = cbor::options()) {
        auto src = async_only(doc, piece);
        auto a = parse_stream(io::reader(src), mp, o);
        auto s = parse_stream(io::reader(make_tracked<dribble>(doc, piece)), mp, o);
        EXPECT_EQ(a.has_value(), s.has_value()) << mp << " piece " << piece;
        if (a && s) {
            EXPECT_EQ(*a, *s) << mp << " piece " << piece;
        }
        if (!a && !s) {
            EXPECT_EQ(a.error().code(), s.error().code()) << mp << " piece " << piece;
            EXPECT_EQ(a.error().offset(), s.error().offset()) << mp << " piece " << piece;
        }
        return std::pair(std::move(a), src->pos);
    };
    for (bool mp : {false, true}) {
        // nothing
        auto [empty, at0] = same("", 1, mp);
        ASSERT_FALSE(empty);
        EXPECT_EQ(empty.error().code(), errc::unexpected_end);
        EXPECT_EQ(empty.error().offset(), 0u);
        EXPECT_EQ(at0, 0u);
        // one item, then the next from the same source
        auto src = async_only(std::string("\x01\x02", 2), 1);
        auto one = parse_stream(io::reader(src), mp);
        ASSERT_TRUE(one.has_value());
        EXPECT_EQ(*exact_int(*one), 1);
        EXPECT_EQ(src->pos, 1u);
        auto two = parse_stream(io::reader(src), mp);
        ASSERT_TRUE(two.has_value());
        EXPECT_EQ(*exact_int(*two), 2);
        auto end = parse_stream(io::reader(src), mp);
        ASSERT_FALSE(end);
        EXPECT_EQ(end.error().code(), errc::unexpected_end);
        // split across pieces
        const std::string doc = small_items(301, mp);
        for (size_t piece : {size_t(1), size_t(3)}) {
            auto [v, at] = same(doc, piece, mp);
            ASSERT_TRUE(v.has_value());
            EXPECT_EQ(v->size(), 301u);
            EXPECT_EQ(at, doc.size());
        }
        // the stream ends inside an item: in a head's argument, in the items
        for (size_t cut : {size_t(2), size_t(100)}) {
            auto [v, at] = same(doc.substr(0, cut), 7, mp);
            ASSERT_FALSE(v);
            EXPECT_EQ(v.error().code(), errc::unexpected_end) << mp << " cut " << cut;
            EXPECT_EQ(at, cut);
        }
        // the stream fails part way: the bytes before the failure read
        auto failing_src = async_only(doc, 16);
        failing_src->fail_at = 50;
        auto f = parse_stream(io::reader(failing_src), mp);
        ASSERT_FALSE(f);
        EXPECT_EQ(f.error().code(), errc::io);
        EXPECT_EQ(failing_src->pos, 50u);
        // past max_size: the head of a string of 256 bytes, a max_size of 100
        cbor::options o;
        o.max_size = 100;
        const std::string big = (mp ? std::string("\xc5\x01\x00", 3) : std::string("\x59\x01\x00", 3)) + std::string(256, 'x');
        auto [lim, lim_at] = same(big, 4096, mp, o);
        ASSERT_FALSE(lim);
        EXPECT_EQ(lim.error().code(), errc::limit_exceeded);
        EXPECT_EQ(lim_at, 3u);   // the head alone
        // a string of 200 000 bytes, read in pieces as it comes
        const std::string blob = (mp ? std::string("\xc6\x00\x03\x0d\x40", 5) : std::string("\x5a\x00\x03\x0d\x40", 5)) + std::string(200000, 'y');
        auto [s, s_at] = same(blob, 4096, mp);
        ASSERT_TRUE(s.has_value());
        EXPECT_EQ(s->as_bytes().size(), 200000u);
        EXPECT_EQ(s_at, blob.size());
    }
}

// The memory of a json string token over an async-only source, n KB and
// 4n KB (managed memory: counted in Debug): the reader's block, grown by
// doubling, the token's text, a refill's frames, and no block of the
// bounce a piece. The bound per KB of the token: the blocks of the
// doubling, all dead only at the sweep, at most 4 KB (twice the last
// block, which is at most twice the token), the text 1 KB, the frames of
// a refill (the source's async_read and the spawn, one refill a KB) under
// 1 KB: 6 KB; 5472 B measured
TEST(StreamRefill_Tests, AJsonTokenOverAnAsyncOnlySourceIsLinearInMemory) {
    EXPECT_MEMORY_LINEAR([](size_t n) { return json_string_token(n * 1024); },
                         [](const std::string& s) {
                             auto src = async_only(s);
                             return json_token_length(src);
                         },
                         memory_linearity::Options{.n = 256, .peak_per_unit = 6 * 1024, .allocated_per_unit = 6 * 1024});
}

// Many small tokens: the reader's block stays at its first size; what
// grows is a refill's two frames a KB (the source's async_read and the
// spawn, about 700 B each: 1408 B a KB measured, x3.8 for x4); the
// bound 2 KB a KB. The bounce's block of 8 KB a read is gone
TEST(StreamRefill_Tests, ManySmallJsonTokensOverAnAsyncOnlySourceAreLinearInMemory) {
    EXPECT_MEMORY_LINEAR([](size_t n) { return json_small_tokens(n * 1024); },
                         [](const std::string& s) {
                             auto src = async_only(s);
                             return json_tokens(src);
                         },
                         memory_linearity::Options{.n = 256, .peak_per_unit = 2048, .allocated_per_unit = 2048});
}

// The managed bytes of the frame a call `in.async_read(out)` makes, on this
// thread, before its task starts (a task starts suspended; one never
// started is destroyed and reads nothing): the frame of each read of the
// waited pass. Through a wrapper, the wrapper's frame; its source's frame
// is made when the wrapper's task runs
size_t read_frame_bytes(const io::reader& in) {
    sgcl::vector<byte> room(16);
    memory_meter m;
    {
        auto t = in.async_read(room.as_slice(0, 1));
    }
    m.stop();
    return m.managed().allocated_bytes;
}

// The memory of a CBOR and a MessagePack document of n small items over an
// async-only source, n and 4n items (managed memory: counted in Debug),
// read straight and through a limit_reader, counted over every thread
// (Options::process_wide): the waited pass runs on an async worker, where
// the item's buffer and every read's frame are made. The bound per item,
// from what is counted:
//   - the value, measured here as the parse of the same bytes from a span
//     (its slots, 48 B, Cbor_Tests.JsonOfManyItemsMemoryAnItem, and the
//     text, array and map of three items in four);
//   - the item's buffer, 1.25 B an item (four items 1, 2, 1 and 1 bytes),
//     grown by doubling, its blocks dead only at the sweep: at most twice
//     the last, which is at most twice the item: 5 B;
//   - a frame a read, 1.25 reads an item (a head an item and the text's
//     byte), each the source's async_read frame (and, through a
//     limit_reader, the wrapper's frame besides), measured by
//     read_frame_bytes;
//   - a slack of 16 B an item: the size classes of the buffer's blocks and
//     the pages of the value's blocks, rounded apart in the two
//     measurements.
// Printed by this test (Debug, cbor and msgpack alike): the value 90.4 B an
// item, a frame 352 B a read straight and 352 + 512 B through limit_reader;
// measured 535.8 and 1 175.8 B an item against the bounds 551.4 and 1 191.4
// (what is left, 5.4 B, is the buffer in its size classes). With a frame a
// piece more in the waited pass (a piece read by io::async_read_full, as
// async_read_item read on c71907527) it printed 1 495.8 and 2 135.8 B an
// item, 960 B more (1.25 frames of 768 B): over the bounds, where the count
// of the calling thread alone passed. On c71907527 a read of a head was
// io's bounce, a block of 8 KB or more
TEST(StreamRefill_Tests, ManySmallCborAndMsgpackItemsOverAnAsyncOnlySourceAreLinearInMemory) {
    if (!memory_meter::managed_counted) {
        GTEST_SKIP() << "managed allocations are counted in Debug builds only";
    }
    const double reads_an_item = 1.25;
    const double buffer_an_item = 5;
    const double slack = 16;
    for (bool mp : {false, true}) {
        auto gen = [mp](size_t n) { return small_items(n, mp); };
        const auto value = memory_linearity::measure(gen,
                                                     [mp](const std::string& s) {
                                                         auto v = parse_bytes(s, mp);
                                                         return v ? v->size() : 0;
                                                     },
                                                     memory_linearity::Options{.n = 2000, .peak_per_unit = 1e9, .allocated_per_unit = 1e9});
        ASSERT_TRUE(value.ok) << value.describe();
        auto bare = async_only("xy");
        const double source_frame = double(read_frame_bytes(io::reader(bare)));
        const double limit_frame = double(read_frame_bytes(io::reader(io::limit_reader(io::reader(bare), 2))));
        for (bool limited : {false, true}) {
            const double frames = limited ? source_frame + limit_frame : source_frame;
            const double bound = value.allocated_per_unit + buffer_an_item + reads_an_item * frames + slack;
            const auto r = memory_linearity::measure(gen,
                                                     [mp, limited](const std::string& s) {
                                                         auto src = async_only(s);
                                                         auto v = limited ? parse_stream(io::reader(io::limit_reader(io::reader(src), s.size())), mp)
                                                                          : parse_stream(io::reader(src), mp);
                                                         return v ? v->size() : 0;
                                                     },
                                                     memory_linearity::Options{.n = 2000, .peak_per_unit = bound, .allocated_per_unit = bound, .process_wide = true});
            EXPECT_TRUE(r.ok) << (mp ? "msgpack" : "cbor") << (limited ? " through limit_reader: " : ": ") << r.describe();
            std::printf("%s%s: the value %.1f B an item, frames %.0f B a read (source %.0f, limit_reader %.0f); %.1f B an item, bound %.1f\n",
                        mp ? "msgpack" : "cbor", limited ? " through limit_reader" : "", value.allocated_per_unit, frames, source_frame,
                        limited ? limit_frame : 0.0, r.allocated_per_unit, bound);
        }
    }
}

// A JSONC stream of 2 MB and of 8 MB in 1 KB pieces: the work of the read
// grows as the stream, a ratio of the thread's CPU time measured in the
// same run (the least of three each). The bound: linear is 4 (4.3
// measured, with the doubling of the gathered bytes), the defect's
// value-fill of the whole room at every read quadratic (11.9 measured on
// cb6e0d9e0); 8 stands between
TEST(StreamRefill_Tests, AJsoncStreamIsReadInTimeLinearInIt) {
    const std::string small = jsonc_with_comments(size_t(2) << 20);
    const std::string large = jsonc_with_comments(size_t(8) << 20);
    auto least = [](const std::string& text, size_t& elements) {
        double best = 1e9;
        for (int i = 0; i < 3; ++i) {
            double t0 = thread_seconds();
            elements = jsonc_elements(text);
            best = std::min(best, thread_seconds() - t0);
        }
        return best;
    };
    size_t a = 0, b = 0;
    least(small, a);   // warm-up
    double ts = least(small, a);
    double tl = least(large, b);
    EXPECT_GT(a, 1000u);
    EXPECT_GT(b, 4 * a - 16);
    EXPECT_LE(tl / ts, 8.0) << "2 MB " << ts << " s, 8 MB " << tl << " s";
    RecordProperty("ratio_x1000", int(tl / ts * 1000));
}

// A JSONC stream read whole: the bytes gathered by doubling (at most 2
// bytes a byte), the text and its translation (1 each): 4 KB a KB; 3072 B
// measured, in 7 allocations at either size
TEST(StreamRefill_Tests, AJsoncStreamIsLinearInMemory) {
    EXPECT_MEMORY_LINEAR([](size_t n) { return jsonc_with_comments(n * 1024); },
                         [](const std::string& s) { return jsonc_elements(s); },
                         memory_linearity::Options{.n = 256, .peak_per_unit = 4 * 1024, .allocated_per_unit = 4 * 1024});
}

// The refill's edges: an empty async-only stream ends the readers as an
// empty buffer does; a source that fails half-way through a token (after
// 64 KB of a string of 1 MB) fails the reader with the source's error,
// kept for good, as a synchronous source's failure does
TEST(StreamRefill_Tests, TheRefillOfNothingAndOfAFailure) {
    {
        json::reader over_async{io::reader(async_only(""))};
        json::reader over_buffer{io::reader(make_tracked<dribble>(std::string(), 1))};
        EXPECT_EQ(bool(over_async.next()), bool(over_buffer.next()));
        EXPECT_EQ(bool(over_async.last_error()), bool(over_buffer.last_error()));
        csv::reader rows{io::reader(async_only(""))};
        EXPECT_FALSE(rows.next());
        EXPECT_FALSE(rows.last_error());
        auto dec = base64::standard.decoder_from(io::reader(async_only("")));
        EXPECT_EQ(value_of(dec.read_all()).size(), 0u);
    }
    auto src = async_only(json_string_token(size_t(1) << 20));
    src->fail_at = 65536;
    json::reader r{io::reader(src)};
    EXPECT_FALSE(r.next());
    ASSERT_TRUE(r.last_error());
    EXPECT_EQ(r.last_error()->code(), encoding::errc::io);
    EXPECT_FALSE(r.next());
    EXPECT_EQ(src->pos, 65536u);
    auto qp = async_only(std::string(100000, 'q'));
    qp->fail_at = 70000;
    auto dec = quoted_printable::standard.decoder_from(io::reader(qp));
    auto all = dec.read_all();
    ASSERT_FALSE(all);
    EXPECT_TRUE(dec.last_error());
}
