//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// Avro object container files (Apache Avro 1.12, "Object Container Files"):
// fastavro's files read by us and ours by fastavro, every codec both have
// (null, deflate, zstandard, bzip2, xz; snappy needs cramjam in the venv,
// requested: ours checked by the spec's form, the block and a big-endian
// CRC-32 of its uncompressed bytes); typed records; the edges: an empty
// file of no block, refused headers and blocks, the limits.
#include <tests/office/common.h>
#include <tests/common/let_go_plain.h>
#include <tests/common/linearity.h>
#include <tests/common/memory_meter.h>
#include <tests/encoding/document_values.h>
#include <src/core/detail/counted_memory.h>

#include <cstdio>
#include <string>

using namespace office_test;
namespace office = sgcl::office;
namespace enc = sgcl::encoding;

namespace {
    // A counted block in a managed object of its own, let go of as a
    // writer's state lets go of its block (AWriterLetGoOfMidBlockIsCounted)
    struct CountedBlockTwin {
        sgcl::detail::CountedString block;
    };

    const char* Schema = R"({"type":"record","name":"Row","fields":[{"name":"id","type":"long"},{"name":"name","type":"string"},)"
                         R"({"name":"score","type":["null","double"]},{"name":"tags","type":{"type":"array","items":"string"}}]})";

    std::string records_jsonl(int n) {
        std::string out;
        for (int i = 0; i < n; ++i) {
            out += "{\"id\":" + std::to_string(i * 1000003LL - 7) + ",\"name\":\"row " + std::to_string(i) + " zażółć\",\"score\":"
                 + (i % 3 ? "{\"double\":" + std::to_string(i) + ".5}" : std::string("null")) + ",\"tags\":[" + (i % 2 ? "\"a\",\"bc\"" : "") + "]}\n";
        }
        return out;
    }

    struct row {
        int64_t id = 0;
        sgcl::string name;
        sgcl::optional<double> score;
        sgcl::vector<sgcl::string> tags;
        void describe(sgcl::field_list& f) {
            f.add("id", id);
            f.add("name", name);
            f.add("score", score);
            f.add("tags", tags);
        }
    };
}

// fastavro writes, we read: every codec, blocks of a few records
TEST(OfficeAvroFile, FastavroFilesRead) {
    SKIP_WITHOUT_PYTHON();
    sgcl_test::TempDir dir("office-avro");
    put(dir.path() / "schema.json", Schema);
    std::string jsonl = records_jsonl(300);
    put(dir.path() / "records.jsonl", jsonl);
    for (const char* codec : {"null", "deflate", "zstandard", "bzip2", "xz"}) {
        auto file = (dir.path() / (std::string(codec) + ".avro")).string();
        auto w = py("avro_file_oracle.py", "write " + q((dir.path() / "schema.json").string()) + " " + q((dir.path() / "records.jsonl").string()) + " " + codec + " " + q(file) + " 2000");
        ASSERT_EQ(w.code, 0) << w.out;
        auto r = office::avro_file_reader::open(sgcl::string(file));
        ASSERT_TRUE(r) << codec << ": " << r.error().message();
        EXPECT_EQ(std::string(r->schema().canonical().as_string_view()), std::string(enc::avro_schema(sgcl::string(Schema)).canonical().as_string_view()));
        auto meta = r->metadata();
        auto by = meta.find(sgcl::string("made.by"));
        ASSERT_NE(by, meta.end());
        EXPECT_EQ(std::string(reinterpret_cast<const char*>(by->second.data()), by->second.size()), "fastavro");
        std::string got;
        for (auto& j : r->read_json()) {
            ASSERT_TRUE(j) << codec << ": " << j.error().message();
            got += std::string(j->to_string().as_string_view()) + "\n";
        }
        // the same records, as JSON values
        std::istringstream a(got), b(jsonl);
        std::string x, y;
        int n = 0;
        while (std::getline(b, y)) {
            ASSERT_TRUE(bool(std::getline(a, x))) << codec << " " << n;
            EXPECT_EQ(x, std::string(sgcl::encoding::json::parse(sgcl::string(y)).value().to_string().as_string_view())) << codec << " " << n;
            ++n;
        }
        EXPECT_FALSE(bool(std::getline(a, x)));
        // typed
        size_t count = 0;
        for (auto& v : r->read<row>()) {
            ASSERT_FALSE(true) << "a second pass of a stream reads nothing more";
            (void)v;
        }
        auto again = office::read_avro<row>(sgcl::string(file));
        ASSERT_TRUE(again) << again.error().message();
        ASSERT_EQ(again->size(), 300u);
        EXPECT_EQ((*again)[7].id, 7 * 1000003LL - 7);
        EXPECT_EQ((*again)[7].tags.size(), 2u);
        EXPECT_FALSE((*again)[6].score);
        count = again->size();
        EXPECT_EQ(count, 300u);
    }
}

// We write, fastavro reads: every codec, blocks small and large, metadata of our own
TEST(OfficeAvroFile, OurFilesReadByFastavro) {
    SKIP_WITHOUT_PYTHON();
    sgcl_test::TempDir dir("office-avro");
    std::string jsonl = records_jsonl(500);
    for (auto [codec, name] : {std::pair{office::avro_codec::null, "null"}, std::pair{office::avro_codec::deflate, "deflate"},
                               std::pair{office::avro_codec::zstd, "zstandard"}, std::pair{office::avro_codec::bzip2, "bzip2"},
                               std::pair{office::avro_codec::xz, "xz"}}) {
        for (uint64_t block : {uint64_t(100), uint64_t(1) << 20}) {
            auto file = (dir.path() / (std::string(name) + std::to_string(block) + ".avro")).string();
            office::avro_write_options o;
            o.codec = codec;
            o.block_bytes = block;
            const std::string maker = "sgcl";
            auto maker_bytes = bytes(maker);
            o.metadata.insert_or_assign(sgcl::string("made.by"), sgcl::vector<std::byte>(maker_bytes.begin(), maker_bytes.end()));
            auto w = office::avro_file_writer::create(sgcl::string(file), enc::avro_schema(sgcl::string(Schema)), o);
            ASSERT_TRUE(w) << w.error().message();
            std::istringstream in(jsonl);
            std::string line;
            while (std::getline(in, line)) {
                ASSERT_TRUE(w->write_json(sgcl::encoding::json::parse(sgcl::string(line)).value()));
            }
            ASSERT_TRUE(w->close());
            auto r = py("avro_file_oracle.py", "read " + q(file));
            ASSERT_EQ(r.code, 0) << r.out;
            std::string expect = std::string(name) + "\nmade.by=sgcl\n";
            std::istringstream b(jsonl);
            while (std::getline(b, line)) {
                // fastavro's JSON writer: its own spacing; compared as values below
                (void)line;
            }
            ASSERT_EQ(r.out.substr(0, expect.size()), expect) << r.out.substr(0, 200);
            std::istringstream got(r.out.substr(expect.size()));
            std::istringstream want(jsonl);
            std::string x, y;
            int n = 0;
            while (std::getline(want, y)) {
                ASSERT_TRUE(bool(std::getline(got, x))) << name << " " << n;
                EXPECT_EQ(sgcl::encoding::json::parse(sgcl::string(x)).value().to_string(), sgcl::encoding::json::parse(sgcl::string(y)).value().to_string());
                ++n;
            }
            EXPECT_EQ(n, 500);
        }
    }
}

// snappy (the spec: each block the snappy block format and the CRC-32 of
// its uncompressed bytes, big-endian): our writer's blocks read back, and
// a block whose CRC-32 is off refused
TEST(OfficeAvroFile, SnappyBlocks) {
    sgcl::io::buffer out;
    office::avro_write_options o;
    o.codec = office::avro_codec::snappy;
    auto schema = enc::avro_schema(sgcl::string(R"("string")"));
    auto w = office::avro_file_writer::create(out, schema, o);
    ASSERT_TRUE(w);
    for (int i = 0; i < 100; ++i) {
        ASSERT_TRUE(w->write_json(sgcl::encoding::json(sgcl::string("text text text " + std::to_string(i)))));
    }
    ASSERT_TRUE(w->close());
    auto data = out.data();
    std::string file(reinterpret_cast<const char*>(data.data()), data.size());
    sgcl::io::buffer in(bytes(file));
    auto r = office::avro_file_reader::open(in);
    ASSERT_TRUE(r) << r.error().message();
    int n = 0;
    for (auto& j : r->read_json()) {
        ASSERT_TRUE(j) << j.error().message();
        EXPECT_EQ(exact_string(*j).value(), "text text text " + std::to_string(n));
        ++n;
    }
    EXPECT_EQ(n, 100);
    // the CRC-32's last byte turned: 16 bytes of sync before the end, its 4 bytes before them
    std::string bad = file;
    bad[bad.size() - 17] ^= 1;
    sgcl::io::buffer in2(bytes(bad));
    auto r2 = office::avro_file_reader::open(in2);
    ASSERT_TRUE(r2);
    bool failed = false;
    for (auto& j : r2->read_json()) {
        if (!j) {
            failed = true;
            EXPECT_EQ(j.error().why(), office::error::reason::corrupt);
            EXPECT_EQ(j.error().part(), "block 0");
        }
    }
    EXPECT_TRUE(failed);
}

TEST(OfficeAvroFile, TypedRoundTripAndResolution) {
    sgcl_test::TempDir dir("office-avro");
    auto path = sgcl::string((dir.path() / "rows.avro").string());
    sgcl::vector<row> rows;
    for (int i = 0; i < 1000; ++i) {
        row r;
        r.id = i;
        r.name = sgcl::string("n" + std::to_string(i));
        if (i % 2) r.score = i * 0.25;
        r.tags.push_back(sgcl::string("t"));
        rows.push_back(r);
    }
    ASSERT_TRUE(office::write_avro(path, rows, {.codec = office::avro_codec::zstd, .block_bytes = 4096}));
    auto back = office::read_avro<row>(path);
    ASSERT_TRUE(back) << back.error().message();
    ASSERT_EQ(back->size(), 1000u);
    EXPECT_EQ((*back)[999].name, "n999");
    EXPECT_EQ(*(*back)[3].score, 0.75);
    // read through a reader's schema: id as a double, a new field with its default
    struct narrow {
        double id = 0;
        sgcl::string extra;
        void describe(sgcl::field_list& f) {
            f.add("id", id);
            f.add("extra", extra);
        }
    };
    auto reader = enc::avro_schema(sgcl::string(R"({"type":"record","name":"row","fields":[{"name":"id","type":"double"},{"name":"extra","type":"string","default":"d"}]})"));
    auto r = office::avro_file_reader::open(path);
    ASSERT_TRUE(r);
    size_t n = 0;
    for (auto& v : r->read<narrow>(reader)) {
        ASSERT_TRUE(v) << v.error().message();
        EXPECT_EQ(v->id, double(n));
        EXPECT_EQ(v->extra, "d");
        ++n;
    }
    EXPECT_EQ(n, 1000u);
}

// An empty writer is refused at the call with the writer's own message
// (DESIGN 782; on afb81e1d0 the empty value's logic_error)
TEST(OfficeAvroFile, AnEmptyWriterIsRefusedAtTheCall) {
    auto schema = enc::avro_schema(sgcl::string(R"("long")"));
    try {
        (void)office::avro_file_writer::create(sgcl::io::writer{}, schema);
        ADD_FAILURE() << "nothing thrown";
    } catch (const std::invalid_argument& e) {
        EXPECT_STREQ(e.what(), "sgcl::office::avro_file_writer: an empty writer");
    }
    EXPECT_THROW((void)office::avro_file_writer::create(sgcl::io::writer{}, schema, {.codec = office::avro_codec::null}), std::invalid_argument);
}

// An empty reader is refused at the call with the reader's own message
// (DESIGN 782; on 3877f085c the empty value's logic_error)
TEST(OfficeAvroFile, AnEmptyReaderIsRefusedAtTheCall) {
    try {
        (void)office::avro_file_reader::open(sgcl::io::reader{});
        ADD_FAILURE() << "nothing thrown";
    } catch (const std::invalid_argument& e) {
        EXPECT_STREQ(e.what(), "sgcl::office::avro_file_reader: an empty reader");
    }
}

TEST(OfficeAvroFile, TheEdges) {
    auto schema = enc::avro_schema(sgcl::string(R"("long")"));
    // a file of no block: its header alone
    sgcl::io::buffer empty;
    auto w = office::avro_file_writer::create(empty, schema, {.codec = office::avro_codec::null});
    ASSERT_TRUE(w);
    ASSERT_TRUE(w->close());
    EXPECT_TRUE(w->close());   // a second close: the first's result
    EXPECT_FALSE(w->write_json(sgcl::encoding::json(1)));
    auto d = empty.data();
    std::string file(reinterpret_cast<const char*>(d.data()), d.size());
    sgcl::io::buffer in(bytes(file));
    auto r = office::avro_file_reader::open(in);
    ASSERT_TRUE(r) << r.error().message();
    int n = 0;
    for (auto& j : r->read_json()) {
        (void)j;
        ++n;
    }
    EXPECT_EQ(n, 0);
    // refused: no magic, a short header, no schema, an unknown codec, a broken sync
    for (std::string bad : {std::string("Obj"), std::string("XXXX"), std::string("Obj\x01", 4), std::string("Obj\x01\x02\x14", 6)}) {
        sgcl::io::buffer b(bytes(bad));
        auto x = office::avro_file_reader::open(b);
        EXPECT_FALSE(x) << bad.size();
    }
    std::string no_schema = std::string("Obj\x01", 4) + "\x02" + "\x14" + "avro.codec" + "\x08" + "null" + std::string(1, '\0') + std::string(16, 's');
    sgcl::io::buffer ns(bytes(no_schema));
    auto x = office::avro_file_reader::open(ns);
    ASSERT_FALSE(x);
    EXPECT_EQ(x.error().why(), office::error::reason::corrupt);
    std::string brotli = file;
    auto at = brotli.find("null");
    brotli.replace(at, 4, "lz9x");
    sgcl::io::buffer bb(bytes(brotli));
    auto y = office::avro_file_reader::open(bb);
    ASSERT_FALSE(y);
    EXPECT_EQ(y.error().why(), office::error::reason::unsupported);
    // a block whose sync differs; a block past max_bytes; records past the block
    sgcl::io::buffer one;
    auto w1 = office::avro_file_writer::create(one, schema, {.codec = office::avro_codec::null});
    ASSERT_TRUE(w1->write_json(sgcl::encoding::json(5)));
    ASSERT_TRUE(w1->close());
    auto od = one.data();
    std::string good(reinterpret_cast<const char*>(od.data()), od.size());
    std::string desync = good;
    desync.back() ^= 1;
    sgcl::io::buffer ds(bytes(desync));
    auto rd = office::avro_file_reader::open(ds);
    ASSERT_TRUE(rd);
    bool failed = false;
    for (auto& j : rd->read_json()) {
        if (!j) {
            failed = true;
            EXPECT_NE(std::string(j.error().message().as_string_view()).find("sync"), std::string::npos) << j.error().message();
        }
    }
    EXPECT_TRUE(failed);
    sgcl::io::buffer small(bytes(good));
    enc::avro_options tiny;
    tiny.max_bytes = 0;
    auto rs = office::avro_file_reader::open(small, tiny);
    EXPECT_FALSE(rs);   // the header's schema is past 0 bytes
    // a block's declared size past what arrives: refused when the bytes end, nothing reserved for it
    std::string cut = good.substr(0, good.size() - 10);
    sgcl::io::buffer cb(bytes(cut));
    auto rc = office::avro_file_reader::open(cb);
    ASSERT_TRUE(rc);
    failed = false;
    for (auto& j : rc->read_json()) {
        failed = failed || !j;
    }
    EXPECT_TRUE(failed);
    // metadata named avro.*: the format's own
    office::avro_write_options mo;
    mo.metadata.insert_or_assign(sgcl::string("avro.mine"), sgcl::vector<std::byte>());
    sgcl::io::buffer mb;
    auto wm = office::avro_file_writer::create(mb, schema, mo);
    ASSERT_FALSE(wm);
    EXPECT_EQ(wm.error().why(), office::error::reason::invalid_argument);
    EXPECT_FALSE(office::avro_file_writer::create(mb, enc::avro_schema()));
    auto missing = office::avro_file_reader::open(sgcl::string("/no/such/file.avro"));
    ASSERT_FALSE(missing);
    EXPECT_EQ(missing.error().why(), office::error::reason::io);
}

// Reading holds a block: the peak does not grow with the blocks (records of
// 8 bytes, blocks of 64 KB: one block's bytes and its decompressed copy at
// a time), bound 64 a record; writing holds a block: the same
TEST(OfficeAvroFile, MemoryIsABlock) {
    auto schema = enc::avro_schema(sgcl::string(R"("long")"));
    auto gen = [&](size_t n) {
        sgcl::io::buffer b;
        auto w = office::avro_file_writer::create(b, schema, {.codec = office::avro_codec::deflate});
        for (size_t i = 0; i < n; ++i) {
            (void)w->write_json(sgcl::encoding::json(int64_t(i) * 1234567));
        }
        (void)w->close();
        auto d = b.data();
        return std::string(reinterpret_cast<const char*>(d.data()), d.size());
    };
    EXPECT_MEMORY_LINEAR(gen, [&](const std::string& f) {
        sgcl::io::buffer in(bytes(f));
        auto r = office::avro_file_reader::open(in);
        size_t n = 0;
        for (auto& j : r->read_json()) {
            n += j.has_value();
        }
        return n;
    }, memory_linearity::Options{.n = 20000, .peak_per_unit = 64, .allocated_per_unit = 512, .which = memory_linearity::memory::unmanaged});
}

// A writer let go of unclosed in the middle of a block, 100 records of 300
// bytes gathered (under block_bytes, 64 KiB: none written yet): the block
// waits for the writer's sweep in counted plain memory (DESIGN 1419), so
// that a loop of such writers brings the collector's cycle by its own
// growth. The control loop makes the same writers, writes no record, and
// does the rest of what the written loop does: it makes the records'
// encodings and drops them (write_json makes a managed encoding of each),
// and it lets go of a counted twin of the block, a CountedString given the
// same 100 appends of 302 bytes (a length of two bytes and the text) in a
// managed object of its own, as the writer's state holds its block. So the
// managed pages and the block's heap cancel. A loop of the written writers
// runs first at each n and is not read: the first loop that takes the
// process to a new count of managed pages adds their headers to the malloc
// heap (328 B a writer here, one slab block of 64 KiB for each 200 writers,
// at both n; a loop of the same kind after it takes none), and the loop
// read first would carry them alone. The counted figures are equal, the
// twin's being its block to the byte (38 912 B: 304 to 38 912 by
// basic_string's growth), and the held bytes a writer more are at most the
// engine's slack (tests/common/let_go_plain.h): that
// is the margin a member left uncounted must pass to show, the slab blocks
// and the noise, 676 B a writer at n = 200 and 169 B at n = 800, and the
// header share of what managed pages the loops took apart (the test prints
// it). A member of 512 B left uncounted fails at n = 800 (the round's
// mutant, DESIGN 1419 round 2). Before DESIGN 1419 the block was on the
// ordinary allocator: 0 counted bytes a writer
TEST(OfficeAvroFile, AWriterLetGoOfMidBlockIsCounted) {
    auto schema = enc::avro_schema(sgcl::string(R"("string")"));
    const std::string text(300, 'r');
    constexpr int Records = 100;
    sgcl::vector<sgcl::encoding::json> records;   // the same records for every writer, made once
    for (int k = 0; k < Records; ++k) {
        records.push_back(sgcl::encoding::json(sgcl::string(text)));
    }
    const std::string record(text.size() + 2, 'x');   // a record's encoding: two bytes of length and the text
    auto written = [&](size_t) {
        auto w = office::avro_file_writer::create(sgcl::io::discard, schema, {.codec = office::avro_codec::null});
        ASSERT_TRUE(w);
        for (int k = 0; k < Records; ++k) {
            ASSERT_TRUE(w->write_json(records[size_t(k)]));
        }
    };
    auto control = [&](size_t) {
        auto w = office::avro_file_writer::create(sgcl::io::discard, schema, {.codec = office::avro_codec::null});
        ASSERT_TRUE(w);
        sgcl::tracked_ptr<CountedBlockTwin> twin = sgcl::make_tracked<CountedBlockTwin>();
        for (int k = 0; k < Records; ++k) {
            auto e = enc::avro::encode_json(records[size_t(k)], schema);   // what write_json makes, dropped
            ASSERT_TRUE(e);
            twin->block.append(record);
        }
    };
    std::string plain;   // the twin's growth on the ordinary allocator: the same basic_string, the request it ends with
    for (int k = 0; k < Records; ++k) {
        plain.append(record);
    }
    const double block = double(plain.capacity() + 1);
    for (size_t n : {size_t(200), size_t(800)}) {
        (void)let_go_plain("avro_writer_mid_block_first", n, written);   // the pages' headers for n writers taken, not read
        LetGoPlain r = let_go_plain("avro_writer_mid_block", n, written);
        LetGoPlain c = let_go_plain("avro_writer_control_with_a_counted_twin", n, control);
        std::printf("let-go: avro_writer_mid_block n=%zu margin (engine_slack) %.0f B a writer\n", n, engine_slack(r, c));
        EXPECT_NEAR(c.counted, block, 1.0) << "n=" << n;
        EXPECT_NEAR(r.counted, c.counted, 1.0) << "n=" << n;
        EXPECT_LE(r.held - c.held, engine_slack(r, c)) << "n=" << n << " slack " << engine_slack(r, c);
    }
}

// A closed writer keeps no block, nor does one left failed (RULES 3.6 e:
// freed at every end of the work; RULES 4 "Errors": a writer whose flush
// failed releases what it gathered). Closed: 100 records written, then
// close(); failed: records written to a sink that takes the file's head and
// refuses the first block (failing_sink, 4 KiB), the block given back at
// that error and every later write refused. Against a control loop of
// writers made the same way with no record written: the held bytes a
// writer more are at most the engine's slack, and the whole held figure a
// writer stays under 4 KiB (its own small state). Before this test (the
// review's mutant with let_go_of_block taken out of close() and the error
// path) a closed writer kept its block until its sweep (48 KiB a writer
// here) and a failed one its block grown past block_bytes (128 KiB)
TEST(OfficeAvroFile, AClosedOrFailedWriterHoldsNoBlock) {
    auto schema = enc::avro_schema(sgcl::string(R"("string")"));
    const std::string text(300, 'r');
    constexpr int Records = 100;
    constexpr int PastBlock = 260;   // 260 records of 302 bytes pass block_bytes (64 KiB): a block is written
    sgcl::vector<sgcl::encoding::json> records;   // the same records for every writer, made once
    for (int k = 0; k < PastBlock; ++k) {
        records.push_back(sgcl::encoding::json(sgcl::string(text)));
    }
    auto closed = [&](bool write) {
        auto w = office::avro_file_writer::create(sgcl::io::discard, schema, {.codec = office::avro_codec::null});
        ASSERT_TRUE(w);
        for (int k = 0; write && k < Records; ++k) {
            ASSERT_TRUE(w->write_json(records[size_t(k)]));
        }
        ASSERT_TRUE(w->close());
    };
    auto failed = [&](bool write) {
        sgcl::tracked_ptr<failing_sink> sink = sgcl::make_tracked<failing_sink>(4096);
        auto w = office::avro_file_writer::create(sgcl::io::writer(sink), schema, {.codec = office::avro_codec::null});
        ASSERT_TRUE(w);
        bool refused = false;
        for (int k = 0; write && k < PastBlock; ++k) {
            refused |= !w->write_json(records[size_t(k)]);
        }
        ASSERT_EQ(refused, write);
        ASSERT_EQ(sink->failures > 0, write);
    };
    for (size_t n : {size_t(200), size_t(800)}) {
        LetGoPlain r = let_go_plain("avro_writer_closed", n, [&](size_t) { closed(true); });
        LetGoPlain c = let_go_plain("avro_writer_closed_none_written", n, [&](size_t) { closed(false); });
        EXPECT_LE(r.held - c.held, engine_slack(r, c)) << "n=" << n << " slack " << engine_slack(r, c);
        EXPECT_LT(r.held, 4096.0) << "n=" << n;
        EXPECT_LT(r.counted, 64.0) << "n=" << n;
        LetGoPlain f = let_go_plain("avro_writer_failed", n, [&](size_t) { failed(true); });
        LetGoPlain g = let_go_plain("avro_writer_failed_none_written", n, [&](size_t) { failed(false); });
        EXPECT_LE(f.held - g.held, engine_slack(f, g)) << "n=" << n << " slack " << engine_slack(f, g);
        EXPECT_LT(f.held, 4096.0) << "n=" << n;
        EXPECT_LT(f.counted, 64.0) << "n=" << n;
    }
}

// A record past the block's keep (twice block_bytes, at least twice
// BufferKeep: 128 KiB) gives its room back at the block's end: a writer
// that wrote one record of 1 MiB and goes on with small ones holds a block
// of small records, not the 1 MiB, for the rest of its work and, let go of,
// for its sweep. Held a writer, counted or not: under what a block of the
// keep takes of the heap (counted_block, the counted allocator's head
// included in a library with assertions), with 16 KiB for the rest (the writer's own small state, the
// headers of the two pages of its 1 MiB value). Before DESIGN 1419 the block kept the room of
// its largest record until close() (1 MiB a writer here)
TEST(OfficeAvroFile, ALargeRecordGivesItsRoomBack) {
    auto schema = enc::avro_schema(sgcl::string(R"("string")"));
    const std::string large(size_t(1) << 20, 'L');
    auto one = [&](size_t) {
        auto w = office::avro_file_writer::create(sgcl::io::discard, schema, {.codec = office::avro_codec::null});
        ASSERT_TRUE(w);
        ASSERT_TRUE(w->write_json(sgcl::encoding::json(sgcl::string(large))));   // past block_bytes: written at once
        for (int k = 0; k < 10; ++k) {
            ASSERT_TRUE(w->write_json(sgcl::encoding::json(sgcl::string("small"))));
        }
    };
    for (size_t n : {size_t(50), size_t(200)}) {
        LetGoPlain r = let_go_plain("avro_writer_after_a_large_record", n, one);
        EXPECT_LT(r.held, counted_block(size_t(128) << 10) + double(16 << 10)) << "n=" << n;
    }
}

namespace {
    std::string zigzag(int64_t v) {
        uint64_t u = (uint64_t(v) << 1) ^ uint64_t(v >> 63);
        std::string out;
        while (u >= 0x80) {
            out += char(uint8_t(u) | 0x80);
            u >>= 7;
        }
        out += char(uint8_t(u));
        return out;
    }

    // A container of no block (our writer's header: its schema, codec and sync marker), and its sync marker
    std::pair<std::string, std::string> header_of(const char* schema, office::avro_codec codec) {
        sgcl::io::buffer b;
        auto w = office::avro_file_writer::create(b, enc::avro_schema(sgcl::string(schema)), {.codec = codec});
        EXPECT_TRUE(w && w->close());
        auto d = b.data();
        std::string file(reinterpret_cast<const char*>(d.data()), d.size());
        return {file, file.substr(file.size() - 16)};
    }

    // A block as the spec writes it: its count, its size, its bytes, the sync marker
    std::string block_of(int64_t count, const std::string& data, const std::string& sync) {
        return zigzag(count) + zigzag(int64_t(data.size())) + data + sync;
    }

    // The records read_json gives and the error that ends them
    std::pair<size_t, office::error> read_all_json(const std::string& file) {
        sgcl::io::buffer in(bytes(file));
        auto r = office::avro_file_reader::open(in);
        EXPECT_TRUE(r) << r.error().message();
        size_t n = 0;
        office::error last;
        if (r) {
            for (auto& j : r->read_json()) {
                if (!j) {
                    last = j.error();
                    break;
                }
                ++n;
            }
        }
        return {n, last};
    }

    std::string bzip2_of(const std::string& raw) {
        auto packed = sgcl::compress::bzip2::compress(bytes(raw));
        return std::string(reinterpret_cast<const char*>(packed.data()), packed.size());
    }
}

// Review c1-g14 C5: a block declared any number of records of no bytes (a
// "null" schema: 2^24 records from 22 bytes, 168 M from 251). Now a block's
// count is held to what its bytes can make: the schema's fewest bytes a
// record, else 1024 in the file and one for each 8 bytes of its blocks
// (encoding::avro's datum budget; AVRO FIX 4: it was 1024 a block, so empty
// blocks of 20 bytes made 1024 records each)
TEST(OfficeAvroFile, ABlocksRecordsHeldToItsBytes) {
    auto [nulls, sync] = header_of(R"("null")", office::avro_codec::null);
    auto refused = read_all_json(nulls + block_of(int64_t(1) << 24, "", sync));
    EXPECT_EQ(refused.first, 0u);
    EXPECT_EQ(refused.second.why(), office::error::reason::limit_exceeded);
    auto taken = read_all_json(nulls + block_of(1000, "", sync) + block_of(24, "", sync));
    EXPECT_EQ(taken.first, 1024u);
    EXPECT_EQ(taken.second.why(), office::error::reason{});
    auto past = read_all_json(nulls + block_of(1024, "", sync) + block_of(3, "", sync));   // the file's 1024, then 3 more from no bytes
    EXPECT_EQ(past.first, 1024u);
    EXPECT_EQ(past.second.why(), office::error::reason::limit_exceeded);
    auto [longs, lsync] = header_of(R"("long")", office::avro_codec::null);
    auto short_block = read_all_json(longs + block_of(100, std::string(10, '\x02'), lsync));   // 100 records of a byte at least, 10 bytes
    EXPECT_EQ(short_block.first, 0u);
    EXPECT_EQ(short_block.second.why(), office::error::reason::corrupt);
}

namespace {
    struct no_fields {
        void describe(sgcl::field_list&) {}
    };

    // The records read<no_fields>() gives and the error that ends them
    std::pair<size_t, office::error> read_all_typed(const std::string& file) {
        sgcl::io::buffer in(bytes(file));
        auto r = office::avro_file_reader::open(in);
        EXPECT_TRUE(r) << r.error().message();
        size_t n = 0;
        office::error last;
        if (r) {
            for (auto& v : r->read<no_fields>()) {
                if (!v) {
                    last = v.error();
                    break;
                }
                ++n;
            }
        }
        return {n, last};
    }

    // A record of an int (when with_int) and n fields of the type null
    std::string nulls_schema(size_t n, bool with_int) {
        std::string s = R"({"type":"record","name":"N","fields":[)";
        if (with_int) {
            s += R"({"name":"i","type":"int"})";
        }
        for (size_t k = 0; k < n; ++k) {
            s += std::string(k || with_int ? "," : "") + R"({"name":"f)" + std::to_string(k) + R"(","type":"null"})";
        }
        return s + "]}";
    }

    // n blocks of 1024 records of n nulls each: a block 20 bytes, its records no bytes, n^2 * 1024 values
    std::string empty_records_file(size_t n) {
        std::string schema = nulls_schema(n, false);
        auto [file, sync] = header_of(schema.c_str(), office::avro_codec::null);
        for (size_t b = 0; b < n; ++b) {
            file += block_of(1024, "", sync);
        }
        return file;
    }
}

// Review c1-g14 re-check C3: a block's records were held by their count
// alone, whatever each walks: 50 blocks (950 bytes) of 1024 records of
// 10 000 nulls walked 5*10^8 values (14.4 s; a 1 MB file some 3 hours).
// Now the records share the file's bound: the values they walk at most
// 1024, the schema's walk and 16 a byte of the blocks (records of no bytes
// also 1024 in the file and one each 8 bytes). On de12e52f8: ratio 15.52 (n 16: n blocks
// of 1024 records of n nulls); now 3.30 (n 256)
TEST(OfficeAvroFile, RecordsWalkBoundedByTheFilesBytes) {
    EXPECT_LINEAR(empty_records_file, [](const std::string& f) { return read_all_typed(f).first; }, linearity::Options{.n = 16, .max_n = 1 << 10});
    // 50 blocks of 1024 records of 10 000 nulls: one record's walk (the schema's), then refused
    std::string schema = nulls_schema(10000, false);
    auto [file, sync] = header_of(schema.c_str(), office::avro_codec::null);
    for (int b = 0; b < 50; ++b) {
        file += block_of(1024, "", sync);
    }
    auto typed = read_all_typed(file);
    EXPECT_EQ(typed.first, 1u);
    EXPECT_EQ(typed.second.why(), office::error::reason::limit_exceeded) << typed.second.message();
    auto as_json = read_all_json(file);
    EXPECT_EQ(as_json.first, 1u);
    EXPECT_EQ(as_json.second.why(), office::error::reason::limit_exceeded) << as_json.second.message();
    // records of a byte (an int 0) and 10 000 nulls: 1024 + 10 002 + 16 * 1024 values allow 2 records of 10 002
    std::string with_int = nulls_schema(10000, true);
    auto [ifile, isync] = header_of(with_int.c_str(), office::avro_codec::null);
    auto ints = read_all_typed(ifile + block_of(1024, std::string(1024, '\0'), isync));
    EXPECT_EQ(ints.first, 2u);
    EXPECT_EQ(ints.second.why(), office::error::reason::limit_exceeded) << ints.second.message();
    // within: 100 records of an int and 3 nulls (5 values a byte): all read
    std::string small = nulls_schema(3, true);
    auto [sfile, ssync] = header_of(small.c_str(), office::avro_codec::null);
    auto fine = read_all_typed(sfile + block_of(100, std::string(100, '\x02'), ssync) + block_of(100, std::string(100, '\x04'), ssync));
    EXPECT_EQ(fine.first, 200u);
    EXPECT_EQ(fine.second.why(), office::error::reason{}) << fine.second.message();
}

namespace {
    // Named types used twice a level: R0 {a: null}, R_k {a: R_(k-1) inline, b: "R_(k-1)"}: 3 * 2^k - 1 values a datum
    std::string reused_types(size_t k) {
        std::string s = R"({"type":"record","name":"R0","fields":[{"name":"a","type":"null"}]})";
        for (size_t i = 1; i <= k; ++i) {
            s = R"({"type":"record","name":"R)" + std::to_string(i) + R"(","fields":[{"name":"a","type":)" + s + R"(},{"name":"b","type":"R)" +
                std::to_string(i - 1) + R"("}]})";
        }
        return s;
    }
}

// Re-check 2 R2-C1: a file of one record of no bytes whose schema reuses
// named types twice a level walked 3 * 2^k - 1 values for free (k 22: a
// 2038-byte file, 1.18 s and 1.48 GB as json; k 40 never ends). Now the
// root's walk is charged in full, the part up to 1024 + 16 a byte of the
// schema's text free once a file: refused. On e926f51fe k 22 was read
TEST(OfficeAvroFile, ARecordOfReusedNamedTypesBoundedByTheText) {
    for (size_t k : {size_t(22), size_t(40)}) {
        std::string schema = reused_types(k);
        auto [file, sync] = header_of(schema.c_str(), office::avro_codec::null);
        file += block_of(1, "", sync);
        auto typed = read_all_typed(file);
        ASSERT_EQ(typed.first, 0u) << "k " << k;
        EXPECT_EQ(typed.second.why(), office::error::reason::limit_exceeded) << typed.second.message();
        auto as_json = read_all_json(file);
        EXPECT_EQ(as_json.first, 0u);
        EXPECT_EQ(as_json.second.why(), office::error::reason::limit_exceeded) << as_json.second.message();
    }
    // k 8 (767 values, within 1024 + 16 a byte of its text): read
    auto [small, ssync] = header_of(reused_types(8).c_str(), office::avro_codec::null);
    auto fine = read_all_json(small + block_of(3, "", ssync));
    EXPECT_EQ(fine.first, 2u);   // 1024 + 767 (the free walk) allow two records of 767; the third is past
    EXPECT_EQ(fine.second.why(), office::error::reason::limit_exceeded);
}

// Review c1-g14 C6: a codec's output had no limit but avro_options::max_bytes
// (a bzip2 block of 197 bytes made 200 MB; 20 of them, 1.8 GB). Now a
// block's records are held to 1000 times its compressed bytes, 64 KiB at
// least, and the decompressed bytes are the block's, not copied again
TEST(OfficeAvroFile, ABlocksRatioIsHeld) {
    auto [file, sync] = header_of(R"("bytes")", office::avro_codec::bzip2);
    std::string big = zigzag(4 << 20) + std::string(4 << 20, '\0');   // one record: 4 MiB of zeros
    std::string packed = bzip2_of(big);
    ASSERT_LT(packed.size() * 1000, big.size());
    auto refused = read_all_json(file + block_of(1, packed, sync));
    EXPECT_EQ(refused.first, 0u);
    EXPECT_EQ(refused.second.why(), office::error::reason::limit_exceeded) << refused.second.message();
    // under the 64 KiB a block may always make: read, past the ratio
    std::string small = zigzag(60000) + std::string(60000, '\0');
    std::string small_packed = bzip2_of(small);
    ASSERT_LT(small_packed.size() * 1000, small.size());
    auto taken = read_all_json(file + block_of(1, small_packed, sync));
    EXPECT_EQ(taken.first, 1u);
    EXPECT_EQ(taken.second.why(), office::error::reason{}) << taken.second.message();
}

// C6's memory: blocks that inflate past the ratio cost nothing each (the
// first refused; before, 4 MiB of decompressed bytes each, and the copy);
// managed (the codec's output), counted in Debug: 70.7 B a block measured
// (the reader's buffer of the file's bytes), bound 1024
TEST(OfficeAvroFile, MemoryOfInflatingBlocks) {
    auto [file, sync] = header_of(R"("bytes")", office::avro_codec::bzip2);
    std::string packed = bzip2_of(zigzag(4 << 20) + std::string(4 << 20, '\0'));
    auto gen = [&](size_t n) {
        std::string f = file;
        for (size_t i = 0; i < n; ++i) {
            f += block_of(1, packed, sync);
        }
        return f;
    };
    EXPECT_MEMORY_LINEAR(gen, [](const std::string& f) { return read_all_json(f).first; },
                         memory_linearity::Options{.n = 4, .peak_per_unit = 1024, .allocated_per_unit = 1024});
}


namespace {
    // A record of one string: the schema {"type":"record","name":"S","fields":[{"name":"s","type":"string"}]},
    // whose record is the string's bytes alone
    struct one_string {
        sgcl::string s;
        void describe(sgcl::field_list& f) {
            f.add("s", s);
        }
    };

    // One record of a generator as text (a record's string, a json's
    // text), or nothing at its end; a failure fails the test and reads as "<error>"
    template<class G>
    sgcl::optional<std::string> step(G& g) {
        if (!g.next()) {
            return sgcl::nullopt;
        }
        auto& v = g.value();
        EXPECT_TRUE(v) << v.error().message();
        if (!v) {
            return std::string("<error>");
        }
        if constexpr (std::is_same_v<std::remove_cvref_t<decltype(*v)>, one_string>) {
            return std::string(v->s.as_string_view());
        } else {
            return std::string(v->to_string().as_string_view());
        }
    }

    // Two generators of one reader stepped in turn, g1 first, each to its
    // end: every record against the model of the file's blocks (a generator
    // takes the file's next block when its own is spent), as the text of
    // the record's value (text1 for g1's records, text2 for g2's). The
    // count of records read
    template<class G1, class G2, class Value, class Text1, class Text2>
    size_t step_in_turn(G1& g1, G2& g2, int blocks, int per_block, Value value, Text1 text1, Text2 text2, const char* what) {
        struct Model {
            int block = -1;
            int i = 0;
        } m[2];
        int next_block = 0;
        auto expect = [&](int g) -> sgcl::optional<std::string> {
            if (m[g].block < 0 || m[g].i == per_block) {
                if (next_block == blocks) {
                    return sgcl::nullopt;
                }
                m[g].block = next_block++;
                m[g].i = 0;
            }
            auto v = value(m[g].block, m[g].i++);
            return g ? text2(v) : text1(v);
        };
        bool end[2] = {false, false};
        size_t n = 0;
        for (size_t turn = 0; !end[0] || !end[1]; ++turn) {
            if (turn % 97 == 96) {
                sgcl::collector::force_collect(true);   // a block nothing holds any more is freed between the steps
            }
            for (int g = 0; g < 2; ++g) {
                if (end[g]) {
                    continue;
                }
                auto got = g ? step(g2) : step(g1);
                auto want = expect(g);
                EXPECT_EQ(got.has_value(), want.has_value()) << what << " g" << g + 1 << " turn " << turn;
                if (got && want) {
                    EXPECT_EQ(*got, *want) << what << " g" << g + 1 << " turn " << turn;
                    ++n;
                } else {
                    end[g] = true;
                }
            }
        }
        return n;
    }
}

// Review of DESIGN 829 (DESIGN 841): a generator holds its block's bytes
// across its co_yields, so a second generator of the same reader, advanced
// in turn, reads its own block while the first keeps reading the first
// block's bytes unchanged (two generators share one stream: each block goes
// to the one that asked for it). On 855b7f590 a generator kept a span into
// the reader's buffer: with the null codec the second generator's _next let
// go of the first's block (over a megabyte taken) and read the next 64 KB
// over it, so the first's next records read as the second block's bytes; with a
// codec the first's span pointed into the decompressed block the state
// dropped. Blocks of over 1 MB (1100 strings of ~1 KB, each a record of one
// string field, so a record's bytes are the string's), made in the spec's
// form; fastavro reads the file to the model's values in the file's order
// where the venv is there
TEST(OfficeAvroFile, TwoGeneratorsOfOneReaderReadTheirOwnBlocks) {
    constexpr int Blocks = 3;
    constexpr int PerBlock = 1100;
    auto value = [](int block, int i) { return std::string(size_t(990 + i % 7), char('a' + block)) + "#" + std::to_string(block * PerBlock + i); };
    auto as_text = [](const std::string& v) { return v; };
    auto as_json = [](const std::string& v) { return "{\"s\":" + std::string(enc::json(sgcl::string(v)).to_string().as_string_view()) + "}"; };
    for (auto codec : {office::avro_codec::null, office::avro_codec::deflate}) {
        const char* name = codec == office::avro_codec::null ? "null" : "deflate";
        auto [file, sync] = header_of(R"({"type":"record","name":"S","fields":[{"name":"s","type":"string"}]})", codec);
        for (int b = 0; b < Blocks; ++b) {
            std::string data;
            for (int i = 0; i < PerBlock; ++i) {
                auto v = value(b, i);
                data += zigzag(int64_t(v.size())) + v;
            }
            if (codec == office::avro_codec::deflate) {
                auto packed = sgcl::compress::flate::compress(bytes(data));
                data = std::string(reinterpret_cast<const char*>(packed.data()), packed.size());
            }
            file += block_of(PerBlock, data, sync);
        }
        // read<T> beside read_json
        {
            sgcl::io::buffer in(bytes(file));
            auto r = office::avro_file_reader::open(in);
            ASSERT_TRUE(r) << name << ": " << r.error().message();
            auto g1 = r->read<one_string>();
            auto g2 = r->read_json();
            EXPECT_EQ(step_in_turn(g1, g2, Blocks, PerBlock, value, as_text, as_json, name), size_t(Blocks) * PerBlock) << name;
        }
        // read<T> beside read<T>
        {
            sgcl::io::buffer in(bytes(file));
            auto r = office::avro_file_reader::open(in);
            ASSERT_TRUE(r) << name << ": " << r.error().message();
            auto g1 = r->read<one_string>();
            auto g2 = r->read<one_string>();
            EXPECT_EQ(step_in_turn(g1, g2, Blocks, PerBlock, value, as_text, as_text, name), size_t(Blocks) * PerBlock) << name;
        }
        // the file's records in the file's order, by fastavro
        if (!python().empty()) {
            sgcl_test::TempDir dir("office-avro");
            auto path = (dir.path() / (std::string(name) + ".avro")).string();
            put(path, file);
            auto read = py("avro_file_oracle.py", "read " + q(path));
            ASSERT_EQ(read.code, 0) << read.out;
            std::istringstream lines(read.out);
            std::string line;
            ASSERT_TRUE(bool(std::getline(lines, line)));
            EXPECT_EQ(line, name);
            size_t k = 0;
            while (std::getline(lines, line)) {
                ASSERT_LT(k, size_t(Blocks) * PerBlock) << name;
                // fastavro's JSON writer: its own spacing; compared as values
                auto parsed = enc::json::parse(sgcl::string(line));
                ASSERT_TRUE(parsed) << name << " record " << k;
                EXPECT_EQ(std::string(parsed->to_string().as_string_view()), as_json(value(int(k / PerBlock), int(k % PerBlock)))) << name << " record " << k;
                ++k;
            }
            EXPECT_EQ(k, size_t(Blocks) * PerBlock) << name;
        }
    }
}

namespace {
    // A block's records as the codec writes them (null: the bytes themselves; deflate: RFC 1951's raw stream)
    std::string packed_of(office::avro_codec codec, const std::string& raw) {
        if (codec == office::avro_codec::null) {
            return raw;
        }
        auto packed = sgcl::compress::flate::compress(bytes(raw));
        return std::string(reinterpret_cast<const char*>(packed.data()), packed.size());
    }

    // A record of one long: the schema {"type":"record","name":"L","fields":[{"name":"v","type":"long"}]},
    // whose record is the long's bytes alone (a value of T needs a record:
    // the blocks of a file of "long" are a file of L's as they are)
    const char* OneLong = R"({"type":"record","name":"L","fields":[{"name":"v","type":"long"}]})";

    struct one_long {
        int64_t v = 0;
        void describe(sgcl::field_list& f) {
            f.add("v", v);
        }
    };

    // The records of a file, read by read<one_long>() (typed, when the
    // file's schema is OneLong) and by read_json() (each record's JSON
    // text), and whether either ended in an error
    struct Longs {
        std::vector<int64_t> typed;
        std::vector<std::string> json;
        bool failed = false;
    };

    Longs read_longs(const std::string& file, bool typed) {
        Longs out;
        if (typed) {
            sgcl::io::buffer in(bytes(file));
            auto r = office::avro_file_reader::open(in);
            EXPECT_TRUE(r) << r.error().message();
            if (!r) {
                out.failed = true;
                return out;
            }
            for (auto& v : r->read<one_long>()) {
                if (!v) {
                    ADD_FAILURE() << v.error().message();
                    out.failed = true;
                    break;
                }
                out.typed.push_back(v->v);
            }
        }
        sgcl::io::buffer in(bytes(file));
        auto r = office::avro_file_reader::open(in);
        EXPECT_TRUE(r) << r.error().message();
        if (!r) {
            out.failed = true;
            return out;
        }
        for (auto& j : r->read_json()) {
            if (!j) {
                ADD_FAILURE() << j.error().message();
                out.failed = true;
                break;
            }
            out.json.push_back(std::string(j->to_string().as_string_view()));
        }
        return out;
    }

    // fastavro's records of the file, one JSON text a line ("" lines of no record left out), or nullopt without the venv
    sgcl::optional<std::vector<std::string>> fastavro_records(const std::string& file, const char* name) {
        if (python().empty()) {
            return sgcl::nullopt;
        }
        sgcl_test::TempDir dir("office-avro");
        auto path = (dir.path() / (std::string(name) + ".avro")).string();
        put(path, file);
        auto read = py("avro_file_oracle.py", "read " + q(path));
        EXPECT_EQ(read.code, 0) << read.out;
        std::istringstream lines(read.out);
        std::string line;
        EXPECT_TRUE(bool(std::getline(lines, line)));
        EXPECT_EQ(line, name);
        std::vector<std::string> out;
        while (std::getline(lines, line)) {
            if (!line.empty()) {
                out.push_back(line);
            }
        }
        return out;
    }
}

// Review of DESIGN 841 (DESIGN 842): a block of no records (count 0, no
// bytes after its codec) is a block like another, anywhere in the file (the
// specification's "Data blocks" sets no least count; the file ends where its
// bytes end): its generator reads none and goes on to the next block. On
// 5c91e166a the generators took such a block for the end of the file, so the
// file of 1 record, an empty block and 1 record read 1 record and no error.
// The expected values are the records the test writes; fastavro reads every
// file to the same records where the venv is there. read_json reads the file
// of "long", read<T> and read_json the same blocks under a record of one
// long (OneLong)
TEST(OfficeAvroFile, AnEmptyBlockIsPassedOver) {
    for (auto codec : {office::avro_codec::null, office::avro_codec::deflate}) {
        const char* name = codec == office::avro_codec::null ? "null" : "deflate";
        auto [head, sync] = header_of(R"("long")", codec);
        auto [rhead, rsync] = header_of(OneLong, codec);
        bool records = false;   // the blocks under rhead's sync marker
        auto block = [&, &sync = sync, &rsync = rsync](std::initializer_list<int64_t> values) {
            std::string raw;
            for (int64_t v : values) {
                raw += zigzag(v);
            }
            return block_of(int64_t(values.size()), packed_of(codec, raw), records ? rsync : sync);
        };
        struct Case {
            const char* what;
            std::string (*blocks)(decltype(block)&);
            std::vector<int64_t> want;
        } cases[] = {
            {"an empty block between two", [](auto& b) { return b({7}) + b({}) + b({-3}); }, {7, -3}},
            {"an empty block first", [](auto& b) { return b({}) + b({1, 2}); }, {1, 2}},
            {"an empty block last", [](auto& b) { return b({1, 2}) + b({}); }, {1, 2}},
            {"only empty blocks", [](auto& b) { return b({}) + b({}) + b({}); }, {}},
            {"empty blocks around and between", [](auto& b) { return b({}) + b({}) + b({5}) + b({}) + b({}) + b({-6, 1LL << 40}) + b({}); },
             {5, -6, 1LL << 40}},
        };
        for (const auto& c : cases) {
            records = false;
            auto file = head + c.blocks(block);
            records = true;
            auto rfile = rhead + c.blocks(block);
            std::vector<std::string> want_json, want_rjson;
            for (int64_t v : c.want) {
                want_json.push_back(std::to_string(v));
                want_rjson.push_back("{\"v\":" + std::to_string(v) + "}");
            }
            auto got = read_longs(file, false);
            EXPECT_FALSE(got.failed) << name << ": " << c.what;
            EXPECT_EQ(got.json, want_json) << name << ": " << c.what;
            auto rgot = read_longs(rfile, true);
            EXPECT_FALSE(rgot.failed) << name << ": " << c.what;
            EXPECT_EQ(rgot.typed, c.want) << name << ": " << c.what;
            EXPECT_EQ(rgot.json, want_rjson) << name << ": " << c.what;
            if (auto oracle = fastavro_records(file, name)) {
                EXPECT_EQ(*oracle, want_json) << name << ": " << c.what << " (fastavro)";
            }
            if (auto oracle = fastavro_records(rfile, name)) {
                // fastavro's JSON writer: its own spacing; compared as values
                ASSERT_EQ(oracle->size(), want_rjson.size()) << name << ": " << c.what << " (fastavro)";
                for (size_t i = 0; i < oracle->size(); ++i) {
                    auto parsed = enc::json::parse(sgcl::string((*oracle)[i]));
                    ASSERT_TRUE(parsed) << (*oracle)[i];
                    EXPECT_EQ(std::string(parsed->to_string().as_string_view()), want_rjson[i]) << name << ": " << c.what << " (fastavro)";
                }
            }
        }
    }
}

// Many empty blocks in a row cost their bytes and keep nothing: 2 records
// around 100 000 empty blocks (18 bytes each in the null codec: a count of
// 0, a size of 0, the sync marker; deflate's adds its stream of no bytes)
// read exactly 2
TEST(OfficeAvroFile, ManyEmptyBlocksInARow) {
    for (auto codec : {office::avro_codec::null, office::avro_codec::deflate}) {
        const char* name = codec == office::avro_codec::null ? "null" : "deflate";
        auto [file, sync] = header_of(OneLong, codec);
        const std::string empty = block_of(0, packed_of(codec, ""), sync);
        if (codec == office::avro_codec::null) {
            EXPECT_EQ(empty.size(), 18u);
        }
        file += block_of(1, packed_of(codec, zigzag(11)), sync);
        for (int i = 0; i < 100000; ++i) {
            file += empty;
        }
        file += block_of(1, packed_of(codec, zigzag(-12)), sync);
        auto got = read_longs(file, true);
        EXPECT_FALSE(got.failed) << name;
        EXPECT_EQ(got.typed, (std::vector<int64_t>{11, -12})) << name;
        EXPECT_EQ(got.json, (std::vector<std::string>{"{\"v\":11}", "{\"v\":-12}"})) << name;
    }
}

// The reader's memory does not grow with a run of empty blocks: one record,
// n empty blocks of the null codec (18 bytes each), one record. The read
// buffer lets go of what was taken past a megabyte, so n = 200 000 (3.6 MB)
// and 800 000 (14.4 MB) hold the same buffer (measured: a peak of 4 065 336
// bytes at both, the read buffer's doublings to 2 MB); bound 2 bytes an
// empty block (a reader that kept anything of a block, or a buffer growing
// with the file, would cost 18 at least). Managed memory is counted in Debug only
TEST(OfficeAvroFile, MemoryOfEmptyBlocksIsFlat) {
    auto [head, sync] = header_of(R"("long")", office::avro_codec::null);
    auto gen = [&, &head = head, &sync = sync](size_t n) {
        std::string file = head + block_of(1, zigzag(11), sync);
        const std::string empty = block_of(0, "", sync);
        file.reserve(file.size() + n * empty.size() + 32);
        for (size_t i = 0; i < n; ++i) {
            file += empty;
        }
        file += block_of(1, zigzag(-12), sync);
        return sgcl::io::buffer(bytes(file));
    };
    EXPECT_MEMORY_LINEAR(gen, [&](const sgcl::io::buffer& in) {
        auto r = office::avro_file_reader::open(in);
        size_t n = 0;
        for (auto& j : r->read_json()) {
            n += j.has_value();
        }
        EXPECT_EQ(n, 2u);
        return n;
    }, memory_linearity::Options{.n = 200000, .peak_per_unit = 2, .allocated_per_unit = 2, .which = memory_linearity::memory::total});
}

// What the reader does today with a block whose count and bytes disagree
// (DESIGN 842 keeps it; the specification sets no other): records left
// over after the count's are corrupt ("bytes past the block's records"), a
// count the bytes cannot hold is corrupt ("more records than the block's
// bytes can hold"), records of no bytes are read from no bytes up to the
// file's budget, and a deflate block of no bytes at all is not a deflate
// stream (corrupt)
TEST(OfficeAvroFile, ABlockWhoseCountAndBytesDisagree) {
    auto [longs, lsync] = header_of(R"("long")", office::avro_codec::null);
    auto past = read_all_json(longs + block_of(0, zigzag(4), lsync));
    EXPECT_EQ(past.first, 0u);
    EXPECT_EQ(past.second.why(), office::error::reason::corrupt);
    EXPECT_NE(std::string(past.second.message().as_string_view()).find("bytes past the block's records"), std::string::npos) << past.second.message();
    auto none = read_all_json(longs + block_of(1, "", lsync));
    EXPECT_EQ(none.first, 0u);
    EXPECT_EQ(none.second.why(), office::error::reason::corrupt);
    EXPECT_NE(std::string(none.second.message().as_string_view()).find("more records than the block's bytes can hold"), std::string::npos) << none.second.message();
    auto [nulls, nsync] = header_of(R"("null")", office::avro_codec::null);
    auto free_records = read_all_json(nulls + block_of(3, "", nsync) + block_of(0, "", nsync) + block_of(2, "", nsync));
    EXPECT_EQ(free_records.first, 5u);
    EXPECT_EQ(free_records.second.why(), office::error::reason{});
    auto [deflated, dsync] = header_of(R"("long")", office::avro_codec::deflate);
    auto no_stream = read_all_json(deflated + block_of(0, "", dsync));
    EXPECT_EQ(no_stream.first, 0u);
    EXPECT_EQ(no_stream.second.why(), office::error::reason::corrupt) << no_stream.second.message();
}
