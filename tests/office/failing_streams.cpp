//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The office writers over an output that fails half-way (inventory 1273,
// office.1, office.2, office.4, office.5; package 1599): arrow_writer in
// both formats, avro_file_writer after whole blocks and inside one, the
// workbook writer's ODS form beside its XLSX form, write_avro(path) and
// write_sheet(path) stopped by the system; and Avro's snappy blocks read
// by a reference. What is left is read by the references the office tests
// run (pyarrow and fastavro from the venv, Python's zipfile), each under
// the tests' time cap (tests/office/common.h's run, capped_run.h).
#include <tests/office/common.h>
#include <tests/common/let_go_plain.h>
#include <tests/encoding/document_values.h>

#include <csignal>
#include <cstdio>
#include <cstring>
#include <dirent.h>
#include <string>
#include <sys/resource.h>
#include <vector>

using namespace office_test;
namespace office = sgcl::office;
namespace enc = sgcl::encoding;

#if !defined(_WIN32)
namespace {
    // An output of the test's own that takes `room` bytes and then fails:
    // the write that passes the room keeps what fits and answers an error
    // saying how far it got (io::writer's contract), and every later write
    // is counted and refused
    struct CutSink {
        using families = sgcl::families<sgcl::io::family::writer>;

        size_t room = 0;
        std::string got;
        bool failed = false;
        int after = 0;

        explicit CutSink(size_t r) : room(r) {}

        sgcl::expected<size_t, sgcl::io::error> write(sgcl::span<const std::byte> d) {
            if (failed) {
                ++after;
                return sgcl::unexpected(sgcl::io::error(std::make_error_code(std::errc::no_space_on_device), "write", "cut"));
            }
            const size_t n = std::min(room, d.size());
            got.append(reinterpret_cast<const char*>(d.data()), n);
            room -= n;
            if (n < d.size()) {
                failed = true;
                return sgcl::unexpected(sgcl::io::error(std::make_error_code(std::errc::no_space_on_device), "write", "cut", n));
            }
            return n;
        }
    };

    sgcl::vector<std::byte> owned(const std::string& s) {
        sgcl::vector<std::byte> v(s.size());
        if (!s.empty()) {
            std::memcpy(v.data(), s.data(), s.size());
        }
        return v;
    }

    // The lines of an arrow_oracle.py dump of the first `batches` batches
    std::string first_batches(const std::string& dump, size_t batches) {
        std::istringstream in(dump);
        std::string line, out;
        while (std::getline(in, line)) {
            if (std::stoul(line.substr(0, line.find(' '))) < batches) {
                out += line + "\n";
            }
        }
        return out;
    }

    // The process's open descriptors
    int open_descriptors() {
        int n = 0;
        if (DIR* d = opendir("/dev/fd")) {
            while (readdir(d)) {
                ++n;
            }
            closedir(d);
        }
        return n;
    }

    // The files the process makes stop at `bytes` (RLIMIT_FSIZE, SIGXFSZ
    // ignored: a write past it fails with EFBIG), as
    // tests/compress/archive_writers.cpp stops its writers
    struct FileSizeLimit {
        rlimit old{};
        void (*old_handler)(int) = nullptr;
        bool set = false;

        explicit FileSizeLimit(rlim_t bytes) {
            if (getrlimit(RLIMIT_FSIZE, &old) != 0) {
                return;
            }
            old_handler = std::signal(SIGXFSZ, SIG_IGN);
            rlimit small = old;
            small.rlim_cur = bytes;
            set = setrlimit(RLIMIT_FSIZE, &small) == 0;
        }

        ~FileSizeLimit() {
            setrlimit(RLIMIT_FSIZE, &old);
            std::signal(SIGXFSZ, old_handler);
        }
    };

    struct Record {
        int64_t id = 0;
        sgcl::string name;
        double score = 0;

        void describe(sgcl::field_list& f) {
            f.add("id", id);
            f.add("name", name);
            f.add("score", score);
        }
    };
}

// arrow_writer over an output that fails: in the file format and the
// stream format, cut where each message ends (the schema, each batch with
// its dictionaries) and inside each, one byte short of the end. The first
// failing call answers office's io error, every later write and close()
// the same error, nothing is written after it, and the output holds a
// prefix of the whole. pyarrow (arrow_oracle.py dump) refuses every prefix
// of the file format, which has no footer; a prefix of the stream format
// cut where a message ends it reads as a whole stream of the batches that
// arrived, the stream format's end being the end marker or the stream's
// end (Arrow's columnar format, "IPC Streaming Format": a writer "can
// signal end-of-stream (EOS) either by writing 8 bytes ... or closing the
// stream interface"), and the library's reader does the same, as
// arrow_reader::batches says ("its end marker or its end ending the
// generator"); one cut inside a message both refuse. The writer's page
// says a writer not closed leaves "a stream without its end marker": true,
// and such a stream reads as complete with fewer batches, which the
// office README's "a writer not closed leaves no valid file" does not hold
// for (the report). Runs in about 4 s (a pyarrow start a cut).
TEST(OfficeFailingStreams, ArrowWriterOverAnOutputThatFails) {
    SKIP_WITHOUT_PYTHON();
    sgcl_test::TempDir dir("office-arrow-cut");
    const std::string source = (dir.path() / "src.arrow").string();
    ASSERT_EQ(py("arrow_oracle.py", "write " + q(source) + " file none 3").code, 0);
    auto r = office::arrow_reader::open(sgcl::string(source));
    ASSERT_TRUE(r);
    sgcl::vector<office::record_batch> batches;
    for (auto& b : r->batches()) {
        ASSERT_TRUE(b);
        batches.push_back(*b);
    }
    ASSERT_EQ(batches.size(), 3u);
    int runs = 0;
    for (bool file : {true, false}) {
        SCOPED_TRACE(file ? "the file format" : "the stream format");
        office::arrow_write_options o;
        o.file = file;
        // the whole, and where each call's bytes end
        sgcl::tracked_ptr<CutSink> all = sgcl::make_tracked<CutSink>(SIZE_MAX);
        std::vector<size_t> ends;
        {
            auto w = office::arrow_writer::create(sgcl::io::writer(all), r->schema(), o);
            ASSERT_TRUE(w) << w.error().message();
            ends.push_back(all->got.size());
            for (const auto& b : batches) {
                ASSERT_TRUE(w->write(b));
                ends.push_back(all->got.size());
            }
            ASSERT_TRUE(w->close());
        }
        const std::string full = all->got;
        ASSERT_GT(ends[0], 0u) << "the schema written at create";
        const std::string whole_path = (dir.path() / (std::string(file ? "f" : "s") + "-whole.arrow")).string();
        put(whole_path, full);
        auto whole_dump = py("arrow_oracle.py", "dump " + q(whole_path));
        ++runs;
        ASSERT_EQ(whole_dump.code, 0) << whole_dump.out.substr(0, 400);
        // the cuts: where each call's bytes end, inside each, one short of the end
        struct Cut {
            size_t at;
            size_t batches;   // the whole batches before it, when it is where a message ends
            bool at_end;
        };
        std::vector<Cut> cuts;
        for (size_t k = 0; k < ends.size(); ++k) {
            const size_t from = k == 0 ? 0 : ends[k - 1];
            cuts.push_back({from + (ends[k] - from) / 2, k, false});
            cuts.push_back({ends[k], k, true});
        }
        cuts.push_back({full.size() - 1, batches.size(), false});
        for (const Cut& c : cuts) {
            if (c.at >= full.size()) {
                continue;
            }
            SCOPED_TRACE("cut at " + std::to_string(c.at) + " of " + std::to_string(full.size()));
            sgcl::tracked_ptr<CutSink> sink = sgcl::make_tracked<CutSink>(c.at);
            sgcl::optional<office::error> first;
            auto w = office::arrow_writer::create(sgcl::io::writer(sink), r->schema(), o);
            if (!w) {
                first = w.error();
            } else {
                for (const auto& b : batches) {
                    auto done = w->write(b);
                    if (!done && !first) {
                        first = done.error();
                    } else if (first) {
                        ASSERT_FALSE(done) << "a write after the failure";
                        EXPECT_EQ(done.error(), *first) << "the first error kept";
                    }
                }
                auto closed = w->close();
                if (!first) {
                    ASSERT_FALSE(closed) << "the output failed and nothing said so";
                    first = closed.error();
                } else {
                    ASSERT_FALSE(closed);
                    EXPECT_EQ(closed.error(), *first) << "close() gives the first error";
                }
            }
            ASSERT_TRUE(first);
            EXPECT_EQ(first->why(), office::error::reason::io) << first->message();
            EXPECT_EQ(sink->after, 0) << "nothing written after the failure";
            ASSERT_EQ(sink->got, full.substr(0, c.at)) << "a prefix of the whole";
            const std::string path = (dir.path() / ("cut" + std::to_string(runs) + ".arrow")).string();
            put(path, sink->got);
            auto read = py("arrow_oracle.py", "dump " + q(path));
            ++runs;
            auto own = office::arrow_reader::from_bytes(owned(sink->got).as_slice());
            size_t own_batches = 0;
            bool own_failed = !own;
            if (own) {
                for (auto& b : own->batches()) {
                    if (!b) {
                        own_failed = true;
                        break;
                    }
                    ++own_batches;
                }
            }
            if (file || !c.at_end) {
                EXPECT_NE(read.code, 0) << "pyarrow reads a cut " << (file ? "file" : "message") << ":\n" << read.out.substr(0, 400);
                EXPECT_TRUE(own_failed) << "the library reads a cut " << (file ? "file" : "message");
            } else {
                // a whole stream of the batches that arrived
                ASSERT_EQ(read.code, 0) << read.out.substr(0, 400);
                EXPECT_EQ(read.out, first_batches(whole_dump.out, c.batches));
                EXPECT_FALSE(own_failed);
                EXPECT_EQ(own_batches, c.batches);
            }
        }
    }
    std::printf("[ refs     ] arrow prefixes by pyarrow: %d runs of a reference, 0 dropped\n", runs);
}

// Avro's snappy codec read by a reference: fastavro (the venv's; the
// names listed in its site-packages: fastavro 1.13.1 and cramjam 2.14.0,
// whose snappy fastavro's snappy codec reads) reads a file the library
// wrote with snappy blocks, small blocks and one past 64 KiB, to the
// records written; the Go module cache holds no Avro package. Runs in
// about 0.3 s.
TEST(OfficeFailingStreams, AvroSnappyReadByFastavro) {
    SKIP_WITHOUT_PYTHON();
    sgcl_test::TempDir dir("office-avro-snappy");
    auto schema = enc::avro_schema(sgcl::string(R"({"type":"record","name":"R","fields":[{"name":"id","type":"long"},{"name":"text","type":"string"}]})"));
    int runs = 0;
    for (uint64_t block : {uint64_t(200), uint64_t(1) << 20}) {
        const std::string path = (dir.path() / ("snappy" + std::to_string(block) + ".avro")).string();
        office::avro_write_options o;
        o.codec = office::avro_codec::snappy;
        o.block_bytes = block;
        auto w = office::avro_file_writer::create(sgcl::string(path), schema, o);
        ASSERT_TRUE(w) << w.error().message();
        std::vector<std::string> want;
        for (int i = 0; i < 2000; ++i) {
            // texts that compress (repeats) and texts that do not
            std::string text = i % 3 ? std::string(size_t(i % 50), char('a' + i % 26)) : std::to_string(uint64_t(i) * 2654435761u);
            const std::string record = "{\"id\":" + std::to_string(i) + ",\"text\":\"" + text + "\"}";
            want.push_back(std::string(enc::json::parse(sgcl::string(record)).value().to_string().as_string_view()));
            ASSERT_TRUE(w->write_json(enc::json::parse(sgcl::string(record)).value()));
        }
        ASSERT_TRUE(w->close());
        auto read = py("avro_file_oracle.py", "read " + q(path));
        ++runs;
        ASSERT_EQ(read.code, 0) << read.out.substr(0, 400);
        std::istringstream in(read.out);
        std::string line;
        ASSERT_TRUE(bool(std::getline(in, line)));
        EXPECT_EQ(line, "snappy");
        size_t n = 0;
        while (std::getline(in, line)) {
            ASSERT_LT(n, want.size());
            EXPECT_EQ(std::string(enc::json::parse(sgcl::string(line)).value().to_string().as_string_view()), want[n]) << n;
            ++n;
        }
        EXPECT_EQ(n, want.size()) << "block " << block;
    }
    std::printf("[ refs     ] avro snappy by fastavro: %d runs of a reference, 0 dropped\n", runs);
}

// avro_file_writer over an output that fails after whole blocks and inside
// one: the first failing call answers office's io error, every later write
// and close() the same, nothing written after it, the output a prefix of
// the whole. A container has no end mark (Avro 1.12, "Object Container
// Files": a header, then blocks each ended by the sync marker), so a cut
// where a block ends is a whole file of the blocks before it, which
// fastavro and the library's reader read as such; a cut inside a block
// both refuse. The page: "A writer not closed leaves its last block
// unwritten" (true; the records of whole blocks read back). Runs in about
// 2 s (a fastavro start a cut).
TEST(OfficeFailingStreams, AvroWriterOverAnOutputThatFails) {
    SKIP_WITHOUT_PYTHON();
    sgcl_test::TempDir dir("office-avro-cut");
    auto schema = enc::avro_schema(sgcl::string(R"("string")"));
    office::avro_write_options o;
    o.codec = office::avro_codec::null;
    o.block_bytes = 1000;
    std::vector<std::string> texts;
    for (int i = 0; i < 100; ++i) {
        texts.push_back("record " + std::to_string(i) + " " + std::string(size_t(40 + i % 30), 'x'));
    }
    // the whole, and where each call's bytes end
    sgcl::tracked_ptr<CutSink> all = sgcl::make_tracked<CutSink>(SIZE_MAX);
    std::vector<size_t> ends;
    {
        auto w = office::avro_file_writer::create(sgcl::io::writer(all), schema, o);
        ASSERT_TRUE(w);
        ends.push_back(all->got.size());
        for (const auto& t : texts) {
            ASSERT_TRUE(w->write_json(enc::json(sgcl::string(t))));
            ends.push_back(all->got.size());
        }
        ASSERT_TRUE(w->close());
    }
    const std::string full = all->got;
    // where a block ends (the records before it are those the references read)
    struct Cut {
        size_t at;
        bool at_end;
    };
    std::vector<Cut> cuts;
    size_t blocks = 0;
    for (size_t k = 1; k < ends.size(); ++k) {
        if (ends[k] != ends[k - 1]) {
            // the call that wrote a block
            cuts.push_back({ends[k - 1] + (ends[k] - ends[k - 1]) / 2, false});
            cuts.push_back({ends[k], true});
            ++blocks;
        }
    }
    ASSERT_GE(blocks, 3u) << "the records span blocks";
    cuts.push_back({ends[0], true});        // the header alone: a file of no block
    cuts.push_back({ends[0] / 2, false});   // inside the header
    cuts.push_back({full.size() - 1, false});
    int runs = 0;
    for (const Cut& c : cuts) {
        SCOPED_TRACE("cut at " + std::to_string(c.at) + " of " + std::to_string(full.size()));
        sgcl::tracked_ptr<CutSink> sink = sgcl::make_tracked<CutSink>(c.at);
        sgcl::optional<office::error> first;
        auto w = office::avro_file_writer::create(sgcl::io::writer(sink), schema, o);
        if (!w) {
            first = w.error();
        } else {
            for (const auto& t : texts) {
                auto done = w->write_json(enc::json(sgcl::string(t)));
                if (!done && !first) {
                    first = done.error();
                } else if (first) {
                    ASSERT_FALSE(done) << "a write after the failure";
                    EXPECT_EQ(done.error(), *first) << "the first error kept";
                }
            }
            auto closed = w->close();
            if (!first) {
                ASSERT_FALSE(closed) << "the output failed and nothing said so";
                first = closed.error();
            } else {
                ASSERT_FALSE(closed);
                EXPECT_EQ(closed.error(), *first) << "close() gives the first error";
            }
        }
        ASSERT_TRUE(first);
        EXPECT_EQ(first->why(), office::error::reason::io) << first->message();
        EXPECT_EQ(sink->after, 0) << "nothing written after the failure";
        // every writer draws its sync marker anew (the header's last 16
        // bytes, after each block again): the whole is held against the
        // cut one under the cut one's marker
        ASSERT_EQ(sink->got.size(), c.at);
        {
            std::string want = full.substr(0, c.at);
            const std::string marker = full.substr(ends[0] - 16, 16);
            for (size_t at = full.find(marker); at != std::string::npos && at < c.at; at = full.find(marker, at + 16)) {
                const size_t n = std::min<size_t>(16, c.at - at);
                want.replace(at, n, sink->got.substr(at, n));
            }
            ASSERT_EQ(sink->got, want) << "a prefix of the whole";
        }
        const std::string path = (dir.path() / ("cut" + std::to_string(runs) + ".avro")).string();
        put(path, sink->got);
        auto read = py("avro_file_oracle.py", "read " + q(path));
        ++runs;
        sgcl::io::buffer in(owned(sink->got));
        auto own = office::avro_file_reader::open(in);
        std::vector<std::string> own_records;
        bool own_failed = !own;
        if (own) {
            for (auto& j : own->read_json()) {
                if (!j) {
                    own_failed = true;
                    break;
                }
                own_records.push_back(std::string(exact_string(*j).value().as_string_view()));
            }
        }
        if (!c.at_end) {
            EXPECT_NE(read.code, 0) << "fastavro reads a cut block:\n" << read.out.substr(0, 400);
            EXPECT_TRUE(own_failed) << "the library reads a cut block";
            continue;
        }
        // a whole file of the blocks before the cut: the first records, in order
        ASSERT_EQ(read.code, 0) << read.out.substr(0, 400);
        std::istringstream lines(read.out);
        std::string line;
        ASSERT_TRUE(bool(std::getline(lines, line)));
        EXPECT_EQ(line, "null");
        size_t n = 0;
        while (std::getline(lines, line)) {
            ASSERT_LT(n, texts.size());
            EXPECT_EQ(std::string(exact_string(enc::json::parse(sgcl::string(line)).value()).value_or(sgcl::string()).as_string_view()), texts[n]);
            ++n;
        }
        EXPECT_FALSE(own_failed);
        ASSERT_EQ(own_records.size(), n) << "the library reads the records fastavro reads";
        for (size_t k = 0; k < n; ++k) {
            EXPECT_EQ(own_records[k], texts[k]);
        }
        if (c.at == ends[0]) {
            EXPECT_EQ(n, 0u) << "the header alone: no record";
        } else {
            EXPECT_GT(n, 0u);
            EXPECT_LT(n, texts.size()) << "the last block unwritten";
        }
    }
    std::printf("[ refs     ] avro prefixes by fastavro: %d runs of a reference, 0 dropped\n", runs);
}

// write_avro(path) and write_sheet(path) over a file the system stops
// after its first 4096 bytes (RLIMIT_FSIZE, SIGXFSZ ignored): the error is
// office's io, and what is left at the path is the half file, the file
// that stood there before gone (the pages promise "the file, made or
// emptied", and nothing of a failure half-way; the report recommends an
// atomic write): 4096 bytes, which fastavro and the library's reader
// refuse (a cut block), and Python's zipfile refuses (no central
// directory) for the workbook, XLSX and ODS. The file's descriptor is
// closed by a collection at the latest; write_avro and the XLSX form of
// write_sheet return with it still open (printed; a finding of the
// report). Runs in about 1 s.
TEST(OfficeFailingStreams, WriteAvroAndWriteSheetLeaveAHalfFile) {
    SKIP_WITHOUT_PYTHON();
    constexpr size_t Limit = 4096;
    sgcl_test::TempDir dir("office-half");
    sgcl::vector<Record> rows;
    for (int i = 0; i < 3000; ++i) {
        rows.push_back(Record{i, sgcl::string("name " + std::to_string(i * 7919)), i * 0.5});
    }
    const std::string old = "the file that stood here before\n";
    int runs = 0;
    struct Save {
        const char* name;
        const char* file;
    };
    const Save saves[] = {{"write_avro", "rows.avro"}, {"write_sheet xlsx", "rows.xlsx"}, {"write_sheet ods", "rows.ods"}};
    for (const Save& v : saves) {
        SCOPED_TRACE(v.name);
        const sgcl::string path((dir.path() / v.file).string());
        put(std::string(path.as_string_view()), old);
        auto save = [&] {
            return std::string_view(v.file).ends_with(".avro") ? office::write_avro(path, rows, {.codec = office::avro_codec::null, .block_bytes = 1024})
                                                                : office::write_sheet(path, rows);
        };
        sgcl::collector::force_collect(true);
        const int before = open_descriptors();
        sgcl::expected<void, office::error> r;
        {
            FileSizeLimit limit(Limit);
            ASSERT_TRUE(limit.set);
            r = save();
        }
        const int after = open_descriptors();
        sgcl::collector::force_collect(true);
        const int swept = open_descriptors();
        // the descriptor: closed by the collector's sweep of the writer at
        // the latest; write_avro and write_sheet's XLSX form leave the file
        // open when they return the error (the writer is never closed on
        // that path; the report: a finding, RULES 3.13), ODS closes it,
        // its failure coming from close() itself
        EXPECT_EQ(swept, before) << "a descriptor still open after a collection";
        std::printf("[ files    ] %s: %d descriptor(s) open when it returned, %d after a collection\n", v.name, after - before, swept - before);
        ASSERT_FALSE(r);
        EXPECT_EQ(r.error().why(), office::error::reason::io) << r.error().message();
        const std::string left = slurp(fs::path(std::string(path.as_string_view())));
        EXPECT_EQ(left.size(), Limit) << "the first bytes of the new file, the old file gone";
        EXPECT_EQ(left.find(old), std::string::npos);
        if (std::string_view(v.file).ends_with(".avro")) {
            auto read = py("avro_file_oracle.py", "read " + q(std::string(path.as_string_view())));
            ++runs;
            EXPECT_NE(read.code, 0) << "fastavro reads the half file:\n" << read.out.substr(0, 300);
            auto own = office::read_avro<Record>(path);
            EXPECT_FALSE(own) << "the library reads the half file";
        } else {
            auto read = py("zip_head_oracle.py", q(std::string(path.as_string_view())));
            ++runs;
            EXPECT_EQ(read.out.substr(0, 6), "error ") << "zipfile reads the half workbook: " << read.out.substr(0, 300);
            auto own = office::workbook::open(path);
            EXPECT_FALSE(own) << "the library opens the half workbook";
        }
        // the control: nothing stops it, the whole file reads
        ASSERT_TRUE(save());
    }
    std::printf("[ refs     ] half files by fastavro and zipfile: %d runs of a reference, 0 dropped\n", runs);
}

// The workbook writer's ODS form over an output that fails, as its XLSX
// form is tested (xlsx_write.cpp, AFailingStream): rows written until one
// is refused, the first error office's io, every later row refused with
// the same error and close() giving it, nothing written after it; the
// prefix the output holds is refused by Python's zipfile (no central
// directory) and by the library's workbook::open. Both forms, cut early (the
// package's first entries) and late (inside the sheet's entry). Runs in
// about 1 s.
TEST(OfficeFailingStreams, WorkbookWriterOverAnOutputThatFails) {
    SKIP_WITHOUT_PYTHON();
    sgcl_test::TempDir dir("office-workbook-cut");
    int runs = 0;
    for (auto format : {office::workbook_format::ods, office::workbook_format::xlsx}) {
        const bool ods = format == office::workbook_format::ods;
        SCOPED_TRACE(ods ? "ods" : "xlsx");
        for (size_t room : {size_t(100), size_t(3000), size_t(40000)}) {
            SCOPED_TRACE("room " + std::to_string(room));
            sgcl::tracked_ptr<CutSink> sink = sgcl::make_tracked<CutSink>(room);
            sgcl::optional<office::error> first;
            auto w = office::workbook_writer::create(sgcl::io::writer(sink), {.format = format});
            if (!w) {
                first = w.error();
            } else {
                if (auto a = w->add_sheet("S"); !a) {
                    first = a.error();
                }
                for (int i = 0; i < 20000; ++i) {
                    auto done = w->write_row({i, sgcl::string("a text that takes room " + std::to_string(i * 7919)), 1.5 * i});
                    if (!done && !first) {
                        first = done.error();
                    } else if (first) {
                        ASSERT_FALSE(done) << "a row after the failure";
                        EXPECT_EQ(done.error(), *first) << "the first error kept";
                        break;
                    }
                }
                auto closed = w->close();
                ASSERT_FALSE(closed);
                if (first) {
                    EXPECT_EQ(closed.error(), *first) << "close() gives the first error";
                } else {
                    first = closed.error();
                }
            }
            ASSERT_TRUE(first);
            EXPECT_EQ(first->why(), office::error::reason::io) << first->message();
            EXPECT_EQ(sink->after, 0) << "nothing written after the failure";
            EXPECT_EQ(sink->got.size(), room) << "the output full to its room";
            const std::string path = (dir.path() / ("cut" + std::to_string(runs) + (ods ? ".ods" : ".xlsx"))).string();
            put(path, sink->got);
            auto read = py("zip_head_oracle.py", q(path));
            ++runs;
            EXPECT_EQ(read.out.substr(0, 6), "error ") << "zipfile reads the prefix: " << read.out.substr(0, 300);
            auto own = office::workbook::open(sgcl::string(path));
            EXPECT_FALSE(own) << "the library opens the prefix";
        }
    }
    std::printf("[ refs     ] workbook prefixes by zipfile: %d runs of a reference, 0 dropped\n", runs);
}

// A closed ODS writer keeps none of its rows, nor does one left failed, as
// the XLSX form's (xlsx_write.cpp, AClosedOrFailedWriterHoldsNoText, its
// control loops): closed after 160 rows of ten numbers; failed on an
// output that takes 1 KiB and refuses the rest, 4000 rows (about 1 MB of
// XML) kept deflated as the page says until close(), whose writing fails,
// every later row refused. The held bytes a writer more than the control's
// (made the same way, no row written) are at most the engine's slack: the
// rows' log is given back at close() and at its failure. Unlike the XLSX
// form's (under 4 KiB a writer, nothing counted), an ODS writer closed or
// failed holds about 14 KiB of counted memory until its sweep whatever it
// wrote (the report: a finding, RULES 3.6 e); the bound here, 16 KiB,
// holds that figure until it is fixed.
TEST(OfficeFailingStreams, AClosedOrFailedOdsWriterHoldsNoText) {
    constexpr int Rows = 160;
    constexpr int PastFlush = 4000;
    sgcl::vector<sgcl::vector<office::cell_value>> rows;
    for (int r = 0; r < PastFlush; ++r) {
        sgcl::vector<office::cell_value> row;
        for (int c = 0; c < 10; ++c) {
            row.push_back(office::cell_value(r * 0.25 + c));
        }
        rows.push_back(std::move(row));
    }
    const office::workbook_write_options o{.format = office::workbook_format::ods};
    auto closed = [&](size_t, bool write) {
        auto w = office::workbook_writer::create(sgcl::io::discard, o);
        ASSERT_TRUE(w);
        ASSERT_TRUE(w->add_sheet("S"));
        for (int r = 0; write && r < Rows; ++r) {
            ASSERT_TRUE(w->write_row(rows[size_t(r)]));
        }
        ASSERT_TRUE(w->close());
    };
    auto failed = [&](size_t, bool write) {
        sgcl::tracked_ptr<failing_sink> sink = sgcl::make_tracked<failing_sink>(1024);
        auto w = office::workbook_writer::create(sgcl::io::writer(sink), o);
        ASSERT_TRUE(w);
        ASSERT_TRUE(w->add_sheet("S"));
        for (int r = 0; write && r < PastFlush; ++r) {
            ASSERT_TRUE(w->write_row(rows[size_t(r)]));   // kept deflated: nothing goes out before close()
        }
        auto c = w->close();
        ASSERT_FALSE(c);
        EXPECT_EQ(c.error().why(), office::error::reason::io);
        EXPECT_FALSE(w->write_row(rows[0]));
    };
    for (size_t n : {size_t(100), size_t(400)}) {
        LetGoPlain r = let_go_plain("ods_writer_closed", n, [&](size_t i) { closed(i, true); });
        LetGoPlain c = let_go_plain("ods_writer_closed_none_written", n, [&](size_t i) { closed(i, false); });
        EXPECT_LE(r.held - c.held, engine_slack(r, c)) << "n=" << n << " slack " << engine_slack(r, c);
        EXPECT_LT(r.held, 16384.0) << "n=" << n;
        LetGoPlain f = let_go_plain("ods_writer_failed", n, [&](size_t i) { failed(i, true); });
        LetGoPlain g = let_go_plain("ods_writer_failed_none_written", n, [&](size_t i) { failed(i, false); });
        EXPECT_LE(f.held - g.held, engine_slack(f, g)) << "n=" << n << " slack " << engine_slack(f, g);
        EXPECT_LT(f.held, 16384.0) << "n=" << n;
        std::printf("[ memory   ] n=%zu: an ODS writer closed holds %.0f bytes (%.0f counted), failed %.0f (%.0f counted)\n", n, r.held, r.counted, f.held, f.counted);
    }
}
#endif
