//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The working blocks of encoding's holders the collector destroys, in
// counted plain memory (DESIGN 1418; RULES 3.6 e, pitfall 34): the readers'
// working arrays (json's keys of the objects open and its levels, csv's
// record and the ends of its fields, xml's scratch and the places of a tag's
// attributes), the writers' texts and what they keep beside them (the levels
// open, the open elements and their names, a tag's attributes and their
// index), a quoted-printable stream's buffer, a compound file writer's index
// of paths.
//
// Four properties of each:
//   - a live holder's blocks are counted: the count, settled first, rises by
//     at least the sum of every counted member the input fills while the
//     holder lives (read on the holder's thread, whose word plain_bytes.h
//     brings first), so that one member left on the ordinary allocator falls
//     below it. Before DESIGN 1418 these blocks were managed (DESIGN 870 point
//     5) and the count did not move: these checks fail there;
//   - every block of a holder's state made through a handle or a writer's
//     state is in the counted form, and a block of one call's work is not
//     (counted_forms.cpp: EveryBlockOfAHoldersStateIsCounted,
//     OneCallsBlocksArePlain): the
//     member a live check's input does not fill, or fills below the noise,
//     is seen there;
//   - a holder let go of mid-work keeps for the sweep nothing but its
//     reported blocks: the loop of tests/common/let_go_plain.h, Holders let
//     go of with the collector parked at a cycle's start, so that no cycle
//     sweeps the loop before its second reading, against a control loop of
//     the same holders without the input that grows the members. The holder
//     reports its blocks where it is let go of (BlockReport: the bytes each
//     counted block asked for), the twin the loop's figures are held to: the
//     count rises by every reported block (a reported block on the ordinary
//     allocator falls short), and the heap by no more than their
//     allocations (tests/common/plain_bytes.h: counted_block, the head of a
//     library with assertions included) and the engine's slack
//     (engine_slack: the managed pages' headers the two loops differ by, two
//     slab blocks and 4 KiB of other threads' mallocs over the loop), so a
//     block the holder does not report, counted or not, of more than that
//     slack (about 1 KiB a holder at 128) fails it. A holder of one block (a
//     quoted-printable stream's buffer, csv::writer's text) takes its
//     block's request from the count; the compound file writer's index from
//     a std::map of the same shape whose allocator notes its blocks. A member
//     the loop's input does not fill only the second property sees;
//   - a holder whose work ended (its input read out, its stream closed or
//     failed, its error) gives its blocks back at once (RULES 3.6 e): the
//     same loop's heap figure, counted and uncounted together, within the
//     slack of the control's. A free taken out of the end of the work shows
//     there (the review of package 1402, F1).
// And one of the uses that stay as they were: a synchronous parse keeps its
// reader's state on its stack (RULES 3.6 d), its blocks on the ordinary
// allocator, so the count does not move while it holds a large key, record
// or token (RULES 3.6 e: a counted type never as the local of a call that
// never suspends); the same input read through a handle, or through a
// task's frame, moves the count by the member at least.
//
// The end of the work at an error, and the round's other fixes, are
// counted_ends.cpp's. Before round 1 of DESIGN 1418 the loops were encoding's
// own, the collector running: its cycles swept the holders during the loop,
// and the bound of the uncounted figure (4 096 B and a word of 64 KB a
// hardware thread over the loop, 16 384 B a holder on 24 threads) let a
// member below it pass (the review of package 1418, D5).
#include <tests/types.h>
#include <tests/common/plain_bytes.h>
#include <tests/encoding/counted_let_go.h>
#include <sgcl/async/coroutine.h>
#include <sgcl/encoding/compound_file.h>
#include <sgcl/encoding/csv.h>
#include <sgcl/encoding/json.h>
#include <sgcl/encoding/quoted_printable.h>
#include <sgcl/encoding/xml.h>
#include <sgcl/io/stream.h>
#include <sgcl/core/detail/handle_word.h>
#include <src/core/detail/counted_memory.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

using namespace sgcl;
using namespace sgcl::encoding;
using namespace encoding_counted;

namespace {
    using sgcl::detail::HandleWord;
    using sgcl::encoding::detail::BlockReport;

    // The bytes a holder's counted blocks asked for, and the heap's bytes
    // they take
    double requested(const BlockReport& r) {
        EXPECT_LE(r.taken, 8u);
        double s = 0;
        for (uint32_t i = 0; i < r.taken && i < 8; ++i) {
            s += double(r.bytes[i]);
        }
        return s;
    }

    double allocated(const BlockReport& r) {
        double s = 0;
        for (uint32_t i = 0; i < r.taken && i < 8; ++i) {
            s += counted_block(r.bytes[i]);
        }
        return s;
    }

    // A live holder's count (Held), and its blocks where the program lets go
    // of it, from the holder's own report (BlockReport: the counted mode of
    // each, the bytes each counted block asked for): the twin a let-go
    // loop's figures are held to
    struct Reporting : Held {
        BlockReport blocks;

        using Held::operator();

        void operator()(json::reader& rd) noexcept {
            (*this)();
            sgcl::encoding::detail::JsonReaderAccess::report(*HandleWord::word(rd).get(), blocks);
        }

        void operator()(csv::reader& rd) noexcept {
            (*this)();
            sgcl::encoding::detail::CsvReaderAccess::report(*HandleWord::word(rd).get(), blocks);
        }

        void operator()(xml::reader& rd) noexcept {
            (*this)();
            sgcl::encoding::detail::XmlReaderAccess::report(*HandleWord::word(rd).get(), blocks);
        }

        void operator()(json::writer& w) noexcept {
            (*this)();
            HandleWord::word(w)->out.report(blocks);
        }

        void operator()(xml::writer& w) noexcept {
            (*this)();
            HandleWord::word(w)->out.report(blocks);
        }
    };

    // A holder let go of mid-work, its blocks reported: the count holds every
    // block it reported (a reported block on the ordinary allocator falls
    // short of it), and the heap holds nothing beyond the reported blocks'
    // allocations and the slack (a block it did not report, counted or not,
    // passes it)
    template<class One>
    void expect_reported(const char* what, One&& one) {
        Reporting control;
        Reporting input;
        const LetGo f = let_go<Reporting>(what, one, &control, &input);
        EXPECT_GE(f.counted(), requested(input.blocks) - requested(control.blocks));
        EXPECT_LE(f.held(), allocated(input.blocks) - allocated(control.blocks) + f.slack());
    }

    // The same for a holder of one counted block (a quoted-printable stream's
    // buffer, csv::writer's text), whose request the count gives: the heap
    // holds nothing beyond that block's allocation and the slack
    void expect_one_block(const LetGo& f) {
        const double in = counted_block(size_t(f.input.counted + 0.5));
        const double ctl = counted_block(size_t(f.control.counted + 0.5));
        EXPECT_LE(f.held(), in - ctl + f.slack());
    }

    // a,b then 1 and a field of `bytes` characters (RFC 4180)
    string record_of(size_t bytes) {
        std::string t = "a,b\n1,";
        t.append(bytes, 'x');
        t += "\n";
        return string(t);
    }

    // <r><!--`bytes` characters--></r> (XML 1.0 section 2.5)
    string comment_of(size_t bytes) {
        std::string t = "<r><!--";
        t.append(bytes, 'x');
        t += "--></r>";
        return string(t);
    }
}

// --- readers ---

namespace {
    // A json::reader of an object of 8 000 keys, read for its first 4 000
    // (or of one key to its end: the control): the keys held for the
    // duplicate check (RFC 8259 section 4: names SHOULD be unique; json::reader
    // refuses a repeated one), 8 bytes a key and its entry
    void json_mid(const string& text, size_t tokens, Reporting& h) {
        json::reader rd(text);
        for (size_t k = 0; k < tokens && rd.next(); ++k) {
        }
        EXPECT_FALSE(rd.last_error());
        h(rd);
    }

    void json_end(const string& text, Held& h) {
        json::reader rd(text);
        while (rd.next()) {
        }
        EXPECT_FALSE(rd.last_error());
        h();
    }

    // A csv::reader of a record of a field of 64 KiB, read as a T that has
    // only a (no row made, no copy of the field kept): the record in its state
    void csv_mid(const string& text, Reporting& h) {
        csv::reader rd(text);
        EXPECT_TRUE(rd.read<ColumnA>());
        h(rd);
    }

    void csv_end(const string& text, Held& h) {
        csv::reader rd(text);
        while (rd.read<ColumnA>()) {
        }
        EXPECT_FALSE(rd.last_error());
        h();
    }

    // An xml::reader of a comment of 64 KiB, decoded into the scanner's
    // scratch, read to the comment, the element still open
    void xml_mid(const string& text, size_t comment, Reporting& h) {
        xml::reader rd(text);
        size_t chars = 0;
        for (int k = 0; k < 2; ++k) {   // the start of r, then the comment
            if (auto t = rd.next()) {
                chars += t->text().size();
            }
        }
        EXPECT_EQ(chars, comment);
        h(rd);
    }

    void xml_end(const string& text, Held& h) {
        xml::reader rd(text);
        while (rd.next()) {
        }
        EXPECT_FALSE(rd.last_error());
        h();
    }
}

// 4 000 keys held, every block of them past its inline room: their bytes (8
// each, 32 000 B), their entries (24 B each, 96 000 B) and the table of
// their indexes (a power of two past twice the keys, 8 192 slots of 4 B:
// 32 768 B); 160 768 B at least
TEST(EncodingCountedHolders, AJsonReadersKeysAreCounted) {
    const string control = object_of_keys(1);
    const string text = object_of_keys(8000);
    auto one = [&](bool input, Reporting& h) { json_mid(input ? text : control, input ? 1 + 2 * 4000 : 3, h); };
    EXPECT_GE(held_counted<Reporting>("json-reader-mid", one), size_t(4000 * 8 + 4000 * 24 + 8192 * 4));
    expect_reported("json-reader-mid", one);
}

TEST(EncodingCountedHolders, AJsonReaderReadToItsEndGivesItsKeysBack) {
    const string control = object_of_keys(1);
    const string text = object_of_keys(8000);
    auto f = let_go("json-reader-end", [&](bool input, Held& h) { json_end(input ? text : control, h); });
    expect_ended(f);
}

// The record's text (1 and the field of 65 536 characters) and its two
// fields' ends (two places of 4 B each a field): 65 553 B at least
TEST(EncodingCountedHolders, ACsvReadersRecordIsCounted) {
    const string control = record_of(1);
    const string text = record_of(size_t(64) << 10);
    auto one = [&](bool input, Reporting& h) { csv_mid(input ? text : control, h); };
    EXPECT_GE(held_counted<Reporting>("csv-reader-mid", one), size_t(65537 + 2 * 2 * 4));
    expect_reported("csv-reader-mid", one);
}

TEST(EncodingCountedHolders, ACsvReaderReadToItsEndGivesItsRecordBack) {
    const string control = record_of(1);
    const string text = record_of(size_t(64) << 10);
    auto f = let_go("csv-reader-end", [&](bool input, Held& h) { csv_end(input ? text : control, h); });
    expect_ended(f);
}

// The comment's 65 536 B of scratch at least (a comment fills no attribute
// place: the places' block is EveryBlockOfAHoldersStateIsCounted's)
TEST(EncodingCountedHolders, AnXmlReadersScratchIsCounted) {
    const string control = comment_of(1);
    const string text = comment_of(size_t(64) << 10);
    auto one = [&](bool input, Reporting& h) { xml_mid(input ? text : control, input ? size_t(64) << 10 : size_t(1), h); };
    EXPECT_GE(held_counted<Reporting>("xml-reader-mid", one), size_t(65536));
    expect_reported("xml-reader-mid", one);
}

TEST(EncodingCountedHolders, AnXmlReaderReadToItsEndGivesItsScratchBack) {
    const string control = comment_of(1);
    const string text = comment_of(size_t(64) << 10);
    auto f = let_go("xml-reader-end", [&](bool input, Held& h) { xml_end(input ? text : control, h); });
    expect_ended(f);
}

// --- writers ---

namespace {
    // A writer of `bytes` characters of text, 100 at a time, into
    // io::discard (of one value: the control), flushed or not
    void json_writer(bool input, Reporting& h, bool flush) {
        const string v(std::string(100, 'x'));
        json::writer w{io::writer(io::discard)};
        w.begin_array();
        for (size_t k = 0; k < (input ? (size_t(64) << 10) / 103 : 1); ++k) {
            w.value(v);
        }
        w.end_array();
        if (flush) {
            EXPECT_TRUE(w.flush());
        }
        h(w);
    }

    void xml_writer(bool input, Reporting& h, bool flush) {
        const string v(std::string(100, 'x'));
        xml::writer w{io::writer(io::discard)};
        w.start(string("e"));
        for (size_t k = 0; k < (input ? (size_t(64) << 10) / 100 : 1); ++k) {
            w.text(v);
        }
        w.end();
        if (flush) {
            EXPECT_TRUE(w.flush());
        }
        h(w);
    }

    void csv_writer(bool input, Held& h, bool flush) {
        const string v(std::string(100, 'x'));
        csv::writer w{io::writer(io::discard)};
        for (size_t k = 0; k < (input ? (size_t(64) << 10) / 101 : 1); ++k) {
            w.write({v});
        }
        if (flush) {
            EXPECT_TRUE(w.flush());
        }
        h();
    }

    void json_unflushed(bool input, Reporting& h) {
        json_writer(input, h, false);
    }

    void json_flushed(bool input, Reporting& h) {
        json_writer(input, h, true);
    }

    void xml_unflushed(bool input, Reporting& h) {
        xml_writer(input, h, false);
    }

    void xml_flushed(bool input, Reporting& h) {
        xml_writer(input, h, true);
    }

    void csv_unflushed(bool input, Held& h) {
        csv_writer(input, h, false);
    }

    void csv_flushed(bool input, Held& h) {
        csv_writer(input, h, true);
    }

    // 30 000 arrays open (100: the control), flushed every 100: the text
    // within its block, the levels 3 bytes each (JsonOut::Level)
    void json_deep(bool input, Reporting& h) {
        json::writer w{io::writer(io::discard)};
        const size_t levels = input ? 30000 : 100;
        for (size_t k = 0; k < levels; ++k) {
            w.begin_array();
            if ((k + 1) % 100 == 0) {
                EXPECT_TRUE(w.flush());
            }
        }
        h(w);
    }

    // 1 000 elements of a name of 20 characters open (one: the control),
    // flushed at each (XML 1.0 section 3.1: the names an end tag repeats)
    void xml_deep(const string& name, size_t levels, Reporting& h) {
        xml::writer w{io::writer(io::discard)};
        for (size_t k = 0; k < levels; ++k) {
            w.start(name);
            EXPECT_TRUE(w.flush());
        }
        EXPECT_EQ(w.depth(), levels);
        h(w);
    }

    // One tag of 1 000 attributes, attribute_0 onwards (one: the control),
    // flushed every 100: past 16 the tag's names are checked through an index
    // (XML 1.0 section 3.1, an attribute name at most once in a tag)
    void xml_attributes(const sgcl::vector<string>& names, size_t count, Reporting& h) {
        const string e("e");
        const string v("v");
        xml::writer w{io::writer(io::discard)};
        w.start(e);
        for (size_t k = 0; k < count; ++k) {
            w.attribute(names[k], v);
            if ((k + 1) % 100 == 0) {
                EXPECT_TRUE(w.flush());
            }
        }
        EXPECT_FALSE(w.last_error());
        h(w);
    }
}

// The whole text gathered, 64 KiB less a value's 103 characters at least
TEST(EncodingCountedHolders, AJsonWritersTextIsCounted) {
    EXPECT_GE(held_counted<Reporting>("json-writer-unflushed", json_unflushed), size_t(65000));
    expect_reported("json-writer-unflushed", json_unflushed);
}

// Flushed, a writer keeps the room of an io block (8 KiB, config::io_buffer_size)
// as the control's writer of a value does: nothing a holder beyond it
TEST(EncodingCountedHolders, AJsonWriterLetGoOfFlushedKeepsAnIoBlock) {
    auto f = let_go<Reporting>("json-writer-flushed", json_flushed);
    expect_ended(f);
}

TEST(EncodingCountedHolders, AnXmlWritersTextIsCounted) {
    EXPECT_GE(held_counted<Reporting>("xml-writer-unflushed", xml_unflushed), size_t(65000));
    expect_reported("xml-writer-unflushed", xml_unflushed);
}

TEST(EncodingCountedHolders, AnXmlWriterLetGoOfFlushedKeepsAnIoBlock) {
    auto f = let_go<Reporting>("xml-writer-flushed", xml_flushed);
    expect_ended(f);
}

// csv::writer's text: 64 KiB less a record's 101 characters at least
TEST(EncodingCountedHolders, ACsvWritersTextIsCounted) {
    EXPECT_GE(held_counted("csv-writer-unflushed", csv_unflushed), size_t(65000));
    auto f = let_go("csv-writer-unflushed", csv_unflushed);
    expect_one_block(f);
}

TEST(EncodingCountedHolders, ACsvWriterLetGoOfFlushedKeepsAnIoBlock) {
    auto f = let_go("csv-writer-flushed", csv_flushed);
    expect_ended(f);
}

// 30 000 levels open, all in the block once past the 32 inline: 90 000 B
// (3 bytes a level: an object or an array, whether it has elements, after a
// key), and the text's block, which held the last 100 '[' before the flush
// emptied it: 90 100 B at least
TEST(EncodingCountedHolders, AJsonWritersLevelsAreCounted) {
    EXPECT_GE(held_counted<Reporting>("json-writer-deep", json_deep), size_t(3 * 30000 + 100));
    expect_reported("json-writer-deep", json_deep);
}

// 1 000 names of 20 characters open, all in the names' block once past the
// 64 inline (20 000 B), the open elements in theirs once past the 8 inline
// (32 B each: 32 000 B), and the text's block, which held the last tag
// before its flush ('<' and the name): 52 021 B at least
TEST(EncodingCountedHolders, AnXmlWritersNamesAreCounted) {
    const string name(std::string(20, 'e'));
    auto one = [&](bool input, Reporting& h) { xml_deep(name, input ? 1000 : 1, h); };
    EXPECT_GE(held_counted<Reporting>("xml-writer-deep", one), size_t(1000 * 20 + 1000 * 32 + 21));
    expect_reported("xml-writer-deep", one);
}

// The names of the element and of 1 000 attributes, attribute_0 to
// attribute_999, in the names' block (1 and 12 890 characters: 10 and the
// digits each), the places of the 984 past the 16 inline (24 B each: 23 616
// B) and their index (a power of two past twice the attributes, 2 048 slots
// of 4 B: 8 192 B): 44 699 B at least (the text, flushed every 100, not
// counted on)
TEST(EncodingCountedHolders, AnXmlWritersAttributesAreCounted) {
    sgcl::vector<string> names;
    for (size_t k = 0; k < 1000; ++k) {
        names.push_back(string("attribute_" + std::to_string(k)));
    }
    auto one = [&](bool input, Reporting& h) { xml_attributes(names, input ? names.size() : 1, h); };
    EXPECT_GE(held_counted<Reporting>("xml-writer-attributes", one), size_t(1 + 12890 + 984 * 24 + 2048 * 4));
    expect_reported("xml-writer-attributes", one);
}

// --- quoted-printable streams ---

namespace {
    // A stream of a text the program holds, 8 KiB a read: the string shared,
    // never copied, so that a stream let go of keeps no plain memory of its own
    struct TextSource {
        using families = sgcl::families<io::family::reader>;

        string text;
        size_t at = 0;

        expected<size_t, io::error> read(span<byte> out) {
            const size_t n = std::min({out.size(), text.size() - at, size_t(8192)});
            std::copy_n(reinterpret_cast<const byte*>(text.data()) + at, n, out.data());
            at += n;
            return n;
        }
    };

    io::reader source_of(const string& text) {
        auto s = tracked_ptr<TextSource>(make_tracked<TextSource>());
        s->text = text;
        return io::reader(s);
    }

    // 8 KiB that each encode to =XX (RFC 2045 section 6.7 rule 1): three
    // characters a byte; a piece of a write (config::io_buffer_size)
    const std::string& encodable() {
        static const std::string bytes(8192, '\xff');
        return bytes;
    }

    // An encoder given 8 KiB (nothing: the control), closed or not: the
    // piece's text in its buffer, 24 576 characters and the soft line breaks
    // (RFC 2045 section 6.7 rule 5: lines of 76 at most)
    void qp_encoder(bool input, Held& h, bool close) {
        auto e = quoted_printable::standard.encoder_to(io::writer(io::discard));
        if (input) {
            const std::string& d = encodable();
            EXPECT_TRUE(e.write(span<const byte>(reinterpret_cast<const byte*>(d.data()), d.size())));
        }
        if (close) {
            EXPECT_TRUE(e.close());
        }
        h();
    }

    void qp_encoder_open(bool input, Held& h) {
        qp_encoder(input, h, false);
    }

    void qp_encoder_closed(bool input, Held& h) {
        qp_encoder(input, h, true);
    }

    // A decoder of 64 KiB of =FF (nothing read: the control), read for one
    // byte, or to its end: the rest of the block it decoded in its buffer (8
    // KiB of text, 2 730 bytes decoded, 2 729 left)
    string decodable() {
        return string(quoted_printable::standard.encode(std::string_view(std::string(size_t(64) << 10, '\xff'))));
    }

    void qp_decoder_mid(const string& text, bool input, Held& h) {
        auto d = quoted_printable::standard.decoder_from(source_of(text));
        if (input) {
            byte one[1];
            EXPECT_TRUE(d.read(span<byte>(one, 1)));
        }
        h();
    }

    void qp_decoder_end(const string& text, bool input, Held& h) {
        auto d = quoted_printable::standard.decoder_from(source_of(text));
        if (input) {
            byte buf[4096];
            for (;;) {
                auto r = d.read(span<byte>(buf, sizeof buf));
                ASSERT_TRUE(r);
                if (!*r) {
                    break;
                }
            }
        }
        h();
    }
}

TEST(EncodingCountedHolders, AQuotedPrintableEncodersBufferIsCounted) {
    EXPECT_GE(held_counted("qp-encoder-mid", qp_encoder_open), size_t(24576));
    auto f = let_go("qp-encoder-mid", qp_encoder_open);
    expect_one_block(f);
}

TEST(EncodingCountedHolders, AQuotedPrintableEncoderClosedGivesItsBufferBack) {
    auto f = let_go("qp-encoder-closed", qp_encoder_closed);
    expect_ended(f);
}

TEST(EncodingCountedHolders, AQuotedPrintableDecodersBufferIsCounted) {
    const string text = decodable();
    auto one = [&](bool input, Held& h) { qp_decoder_mid(text, input, h); };
    EXPECT_GE(held_counted("qp-decoder-mid", one), size_t(2048));
    auto f = let_go("qp-decoder-mid", one);
    expect_one_block(f);
}

TEST(EncodingCountedHolders, AQuotedPrintableDecoderReadToItsEndGivesItsBufferBack) {
    const string text = decodable();
    auto f = let_go("qp-decoder-end", [&](bool input, Held& h) { qp_decoder_end(text, input, h); });
    expect_ended(f);
}

// --- a compound file writer's index ---

namespace {
    // A writer of 2 000 storages, s0000 to s1999 (one: the control): its index
    // of paths, a node of a map and a short path's text inline in its key
    void cfb_writer(bool input, Held& h) {
        compound_file_writer w;
        char path[16];
        for (size_t k = 0; k < (input ? 2000u : 1u); ++k) {
            std::snprintf(path, sizeof path, "s%04zu", k);
            EXPECT_TRUE(w.add_storage(path));
        }
        h();
    }

    // The index's twin: a std::map of the same shape (a key of 24 B, a short
    // path inline in it, and a value of 4), whose allocator notes each block
    // it asks for: the blocks the writer's index asks of the counted
    // allocator for the same paths
    template<class T>
    struct Noting {
        using value_type = T;

        std::vector<size_t>* asked;

        explicit Noting(std::vector<size_t>* a) noexcept
        : asked(a) {
        }

        template<class U>
        Noting(const Noting<U>& o) noexcept
        : asked(o.asked) {
        }

        T* allocate(size_t n) {
            asked->push_back(n * sizeof(T));
            return std::allocator<T>().allocate(n);
        }

        void deallocate(T* p, size_t n) noexcept {
            std::allocator<T>().deallocate(p, n);
        }

        friend bool operator==(const Noting&, const Noting&) noexcept {
            return true;
        }
    };

    struct IndexTwin {
        double requested = 0;
        double allocated = 0;
    };

    IndexTwin index_twin(size_t paths) {
        std::vector<size_t> asked;
        {
            std::map<std::string, uint32_t, std::less<>, Noting<std::pair<const std::string, uint32_t>>> index{Noting<std::pair<const std::string, uint32_t>>(&asked)};
            char path[16];
            for (size_t k = 0; k < paths; ++k) {
                std::snprintf(path, sizeof path, "s%04zu", k);
                index.emplace(std::string(path), uint32_t(k));
            }
        }
        IndexTwin t;
        for (size_t b : asked) {
            t.requested += double(b);
            t.allocated += counted_block(b);
        }
        return t;
    }
}

// 2 000 entries of the index: a node of std::map holds three pointers, a
// colour, a key of 24 B and a value of 4, 64 B at least each. Let go of, a
// writer keeps its index to the sweep: the count holds every block the twin
// asks for, and the heap nothing beyond their allocations and the slack
TEST(EncodingCountedHolders, ACompoundFileWritersIndexIsCounted) {
    EXPECT_GE(held_counted("compound-file-writer", cfb_writer), size_t(2000 * 64));
    auto f = let_go("compound-file-writer", cfb_writer);
    const IndexTwin in = index_twin(2000);
    const IndexTwin ctl = index_twin(1);
    EXPECT_GE(f.counted(), in.requested - ctl.requested);
    EXPECT_LE(f.held(), in.allocated - ctl.allocated + f.slack());
}

// --- a synchronous parse keeps its blocks on the ordinary allocator ---

namespace {
    // A program's stream of a text, handed out 4 KiB a read, that samples
    // the counted plain bytes at each read: what the parse's state holds
    // then, the calling thread's word brought first (plain_bytes.h)
    struct Sampling {
        using families = sgcl::families<io::family::reader>;

        std::string text;
        size_t at = 0;
        size_t start = 0;
        size_t most = 0;   // the most the count rose above start

        expected<size_t, io::error> read(span<byte> out) {
            const size_t now = counted_plain_bytes();
            most = std::max(most, now > start ? now - start : 0);
            const size_t n = std::min({out.size(), text.size() - at, size_t(4096)});
            std::copy_n(reinterpret_cast<const byte*>(text.data()) + at, n, out.data());
            at += n;
            return n;
        }
    };

    tracked_ptr<Sampling> sampling(std::string text) {
        collector::force_collect(true);
        collector::force_collect(true);
        auto s = tracked_ptr<Sampling>(make_tracked<Sampling>());
        s->text = std::move(text);
        s->start = counted_plain_bytes();
        return s;
    }

    // {"<256 KiB key>":1,"b":"<256 KiB value>"}: the first key held for the
    // duplicate check (once its member is read) while the second value's 64
    // reads go on
    std::string json_big_key() {
        return "{\"" + std::string(size_t(256) << 10, 'k') + "\":1,\"b\":\"" + std::string(size_t(256) << 10, 'v') + "\"}";
    }

    // <r>A<!--C-->B<!---->D</r>, A, B and D of 256 KiB, C of 40 KiB: a
    // comment is decoded into the scanner's scratch once whole (XML 1.0
    // section 2.5), the scratch kept between tokens within 64 KiB (the
    // scanner's KeepRoom), so C's 40 KiB lie there while B is read; a tree
    // joins the text of an element that comments split (A and B, 512 KiB,
    // in the builder's text while D is read)
    constexpr size_t Comment = size_t(40) << 10;

    std::string xml_split_text() {
        const std::string piece(size_t(256) << 10, 't');
        return "<r>" + piece + "<!--" + std::string(Comment, 'c') + "-->" + piece + "<!---->" + piece + "</r>";
    }

    constexpr size_t Key = size_t(256) << 10;
}

// json::parse of a stream keeps its reader's state on its stack: the count
// stays where it was while the key is held (a rise below the key's size: the
// lent blocks of other work); json::reader over the same stream, a handle's
// state, moves it by the key at least. json::async_parse, whose state lies in
// its task's frame (counted, RULES 3.6 e), is not sampled so: it finds the
// value's extent through its reads and parses it in one step after the last,
// so its keys fill when no read is left to see them
TEST(EncodingCountedHolders, AJsonParseOfAStreamLeavesTheCountWhereItWas) {
    auto parsed = sampling(json_big_key());
    auto v = json::parse(io::reader(parsed));
    ASSERT_TRUE(v);
    EXPECT_LT(parsed->most, Key / 4);

    auto read = sampling(json_big_key());
    {
        json::reader rd{io::reader(read)};
        while (rd.next()) {
        }
        EXPECT_FALSE(rd.last_error());
    }
    EXPECT_GE(read->most, Key);
}

// The same for xml::parse of a stream: its scanner's scratch and its tree
// builder's text on its stack; xml::reader, a handle's state, moves the count
// by the comment in its scratch at least, xml::async_parse, its frame's
// builder, by the joined text
TEST(EncodingCountedHolders, AnXmlParseOfAStreamLeavesTheCountWhereItWas) {
    auto parsed = sampling(xml_split_text());
    auto v = xml::parse(io::reader(parsed));
    ASSERT_TRUE(v);
    EXPECT_LT(parsed->most, Key / 4);

    auto read = sampling(xml_split_text());
    {
        xml::reader rd{io::reader(read)};
        while (rd.next()) {
        }
        EXPECT_FALSE(rd.last_error());
    }
    EXPECT_GE(read->most, Comment);

    auto awaited = sampling(xml_split_text());
    auto t = sgcl::async::spawn(xml::async_parse(io::reader(awaited)));
    auto w = t.wait();
    ASSERT_TRUE(w);
    EXPECT_GE(awaited->most, 2 * Key);
}

namespace {
    // A field read from its text (core's text form: to_text, from_text) that
    // samples the counted bytes as it is set: the record's text lies in the
    // reader's state then (RFC 4180: the record read whole before its fields)
    struct Probe {
        static inline size_t start = 0;
        static inline size_t most = 0;
        size_t size = 0;

        string to_text() const {
            return string();
        }

        static optional<Probe> from_text(const string& t) {
            const size_t now = counted_plain_bytes();
            most = std::max(most, now > start ? now - start : 0);
            return Probe{t.size()};
        }

        static void reset() {
            collector::force_collect(true);
            collector::force_collect(true);
            start = counted_plain_bytes();
            most = 0;
        }
    };

    struct SampledRow {
        int a = 0;
        Probe b;

        void describe(field_list& f) {
            f.add("a", a);
            f.add("b", b);
        }
    };
}

// csv::parse<T> keeps its reader's state on its stack: the record of a field
// of 256 KiB in it as the record is made into a T, the count where it was;
// csv::reader::read<T>, a handle's state, moves it by the record at least
TEST(EncodingCountedHolders, ACsvParseLeavesTheCountWhereItWas) {
    const string text = record_of(Key);
    Probe::reset();
    auto rows = csv::parse<SampledRow>(text);
    ASSERT_TRUE(rows);
    ASSERT_EQ(rows->size(), size_t(1));
    EXPECT_EQ((*rows)[0].b.size, Key);
    EXPECT_LT(Probe::most, Key / 4);

    Probe::reset();
    {
        csv::reader rd(text);
        auto r = rd.read<SampledRow>();
        ASSERT_TRUE(r);
        EXPECT_EQ(r->b.size, Key);
    }
    EXPECT_GE(Probe::most, Key);
}
