//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// Arrow IPC: pyarrow (the scratch venv's, run as a program:
// tests/office/oracle/arrow_oracle.py) writes a table of every type it has
// — file and stream, plain and LZ4/Zstandard bodies, dictionaries, unions,
// views, run ends — and we read every cell to the oracle's own reading of
// it; we write those batches again and pyarrow reads ours to the same
// cells; typed batches both ways; the reader's refusals and limits.
#include <tests/office/common.h>
#include <tests/common/linearity.h>
#include <tests/common/memory_meter.h>
#include <tests/common/plain_per_object.h>
#include <src/office/arrow_state.h>         // the library's, DESIGN 571: a dictionary's bytes (R2)
#include <src/office/detail/arrow_simd.h>   // the library's, DESIGN 571
#include <tests/common/work_meter.h>

#include <array>
#include <cstdio>
#include <cstring>
#include <map>
#include <optional>
#include <ranges>
#include <vector>

using namespace office_test;
namespace office = sgcl::office;

namespace {
    // Every cell as the oracle prints it: "batch row column\tjson"
    std::string dump(const office::arrow_reader& r) {
        std::string out;
        size_t bi = 0;
        for (auto& b : r.batches()) {
            if (!b) {
                return out + "error: " + std::string(b.error().message().as_string_view());
            }
            for (size_t c = 0; c < b->column_count(); ++c) {
                auto col = b->column(c);
                if (!col) {
                    return out + "error: " + std::string(col.error().message().as_string_view());
                }
                for (uint64_t i = 0; i < b->rows(); ++i) {
                    auto j = col->to_json(i);
                    out += std::to_string(bi) + " " + std::to_string(i) + " " + std::to_string(c) + "\t" +
                           (j ? std::string(j->to_string().as_string_view()) : "error: " + std::string(j.error().message().as_string_view())) + "\n";
                }
            }
            ++bi;
        }
        return out;
    }

    // The oracle's lines with each JSON value read and written again by our
    // json (its numbers' forms: 2.0 is 2)
    std::string normalized(const std::string& lines) {
        std::istringstream in(lines);
        std::string line, out;
        while (std::getline(in, line)) {
            auto tab = line.find('\t');
            auto j = sgcl::encoding::json::parse(sgcl::string(line.substr(tab + 1)));
            out += line.substr(0, tab + 1) + (j ? std::string(j->to_string().as_string_view()) : "?" + line.substr(tab + 1)) + "\n";
        }
        return out;
    }

    std::string sorted_lines(const std::string& s) {
        std::istringstream in(s);
        std::vector<std::string> v;
        std::string line;
        while (std::getline(in, line)) v.push_back(line);
        std::sort(v.begin(), v.end());
        std::string out;
        for (auto& l : v) out += l + "\n";
        return out;
    }

    sgcl::vector<std::byte> file_bytes(const std::string& path) {
        std::string data = slurp(path);
        auto b = bytes(data);
        return sgcl::vector<std::byte>(b.begin(), b.end());
    }
}

TEST(OfficeArrow, WhatPyarrowWritesCellByCell) {
    SKIP_WITHOUT_PYTHON();
    sgcl_test::TempDir dir("office-arrow");
    for (const char* format : {"file", "stream"}) {
        for (const char* codec : {"none", "lz4", "zstd"}) {
            auto path = (dir.path() / (std::string(format) + "-" + codec + ".arrow")).string();
            auto w = py("arrow_oracle.py", "write " + q(path) + " " + format + " " + codec);
            ASSERT_EQ(w.code, 0) << w.out;
            auto expect = py("arrow_oracle.py", "dump " + q(path));
            ASSERT_EQ(expect.code, 0) << expect.out.substr(0, 2000);
            // mapped, in memory, and as a stream of reads
            auto mapped = office::arrow_reader::open(sgcl::string(path));
            ASSERT_TRUE(mapped) << format << " " << codec << ": " << mapped.error().message();
            EXPECT_EQ(first_difference(sorted_lines(dump(*mapped)), sorted_lines(normalized(expect.out))), "") << format << " " << codec;
            EXPECT_EQ(mapped->schema().size(), 40u);
            auto data = file_bytes(path);
            auto in_memory = office::arrow_reader::from_bytes(data);
            ASSERT_TRUE(in_memory);
            EXPECT_EQ(first_difference(sorted_lines(dump(*in_memory)), sorted_lines(normalized(expect.out))), "");
            if (std::string(format) == "stream") {
                sgcl::io::buffer in(data);
                auto streamed = office::arrow_reader::stream(in);
                ASSERT_TRUE(streamed) << streamed.error().message();
                EXPECT_EQ(first_difference(sorted_lines(dump(*streamed)), sorted_lines(normalized(expect.out))), "");
                EXPECT_EQ(streamed->batch_count(), 0u);
            } else {
                EXPECT_EQ(mapped->batch_count(), 2u);   // 7 rows in batches of 4
                auto b1 = mapped->batch(1);
                ASSERT_TRUE(b1);
                EXPECT_EQ(b1->rows(), 3u);
                EXPECT_FALSE(mapped->batch(2));
            }
        }
    }
}

// The accessors on the oracle's table: typed slices, texts, bytes, children, dictionaries
TEST(OfficeArrow, TypedAccessors) {
    SKIP_WITHOUT_PYTHON();
    sgcl_test::TempDir dir("office-arrow");
    auto path = (dir.path() / "t.arrow").string();
    ASSERT_EQ(py("arrow_oracle.py", "write " + q(path) + " file none 7").code, 0);
    auto r = office::arrow_reader::open(sgcl::string(path));
    ASSERT_TRUE(r);
    auto b = r->batch(0);
    ASSERT_TRUE(b);
    EXPECT_EQ(b->rows(), 7u);
    auto i64 = b->column(sgcl::string("i64"));
    ASSERT_TRUE(i64);
    EXPECT_EQ(i64->field().type, office::arrow_type::int64);
    EXPECT_TRUE(i64->field().nullable);
    EXPECT_EQ(i64->int64s()[3], 127LL * 1000000000000000LL);
    EXPECT_TRUE(i64->is_null(1));
    EXPECT_EQ(i64->null_count(), 2u);
    EXPECT_THROW((void)i64->int32s(), std::invalid_argument);
    auto s = b->column(sgcl::string("s"));
    EXPECT_EQ(std::string(s->text(2).data(), s->text(2).size()), "zażółć");
    auto sv = b->column(sgcl::string("sv"));
    EXPECT_EQ(std::string(sv->text(1).data(), sv->text(1).size()), "a string longer than twelve");
    EXPECT_EQ(std::string(sv->text(0).data(), sv->text(0).size()), "short");
    auto ts = b->column(sgcl::string("ts"));
    EXPECT_EQ(ts->field().unit, "us");
    EXPECT_EQ(ts->field().timezone, "UTC");
    auto d = b->column(sgcl::string("dict"));
    EXPECT_TRUE(d->field().dictionary);
    EXPECT_EQ(d->field().type, office::arrow_type::utf8);
    auto dict = d->dictionary();
    EXPECT_EQ(dict.size(), 2u);   // red, blue: the green ones are nulls
    EXPECT_EQ(std::string(dict.text(uint64_t(d->int32s()[3])).data(), 4), "blue");
    auto list = b->column(sgcl::string("list"));
    EXPECT_EQ(list->range(0), (sgcl::pair<uint64_t, uint64_t>(0, 2)));
    EXPECT_EQ(list->child(0).int32s()[1], 2);
    auto st = b->column(sgcl::string("st"));
    EXPECT_EQ(st->child_count(), 2u);
    EXPECT_EQ(st->child(0).field().name, "a");
    EXPECT_THROW((void)st->child(2), std::out_of_range);
    EXPECT_THROW((void)s->text(7), std::out_of_range);
    auto none = b->column(sgcl::string("none"));
    ASSERT_FALSE(none);
    EXPECT_EQ(none.error().why(), office::error::reason::invalid_argument);
    EXPECT_THROW((void)b->column(99), std::out_of_range);
    EXPECT_THROW((void)b->column(b->column_count()), std::out_of_range);
    EXPECT_EQ(b->column(sgcl::string("d128"))->to_json(0)->to_string(), "\"1.23\"");
    EXPECT_EQ(b->column(sgcl::string("f16"))->to_json(2)->to_string(), "65504");
    EXPECT_EQ(b->column(sgcl::string("null"))->to_json(0)->to_string(), "null");
    EXPECT_THROW((void)b->column(sgcl::string("null"))->to_json(7), std::out_of_range);   // a row past the column: the caller's
}

// We write pyarrow's batches again — file and stream, every codec — and pyarrow reads ours to the same cells
TEST(OfficeArrow, OurFilesReadByPyarrow) {
    SKIP_WITHOUT_PYTHON();
    sgcl_test::TempDir dir("office-arrow");
    auto source = (dir.path() / "src.arrow").string();
    ASSERT_EQ(py("arrow_oracle.py", "write " + q(source) + " file none 3").code, 0);
    auto expect = py("arrow_oracle.py", "dump " + q(source));
    auto r = office::arrow_reader::open(sgcl::string(source));
    ASSERT_TRUE(r);
    for (bool file : {true, false}) {
        for (auto c : {office::arrow_compression::none, office::arrow_compression::lz4_frame, office::arrow_compression::zstd}) {
            auto path = (dir.path() / ("ours" + std::to_string(file) + std::to_string(int(c)) + ".arrow")).string();
            office::arrow_write_options o;
            o.file = file;
            o.compression = c;
            o.metadata.insert_or_assign(sgcl::string("made.by"), sgcl::string("sgcl"));
            auto w = office::arrow_writer::create(sgcl::string(path), r->schema(), o);
            ASSERT_TRUE(w) << w.error().message();
            for (auto& b : r->batches()) {
                ASSERT_TRUE(b);
                auto ok = w->write(*b);
                ASSERT_TRUE(ok) << ok.error().message();
            }
            ASSERT_TRUE(w->close());
            auto got = py("arrow_oracle.py", "dump " + q(path));
            ASSERT_EQ(got.code, 0) << got.out.substr(0, 3000);
            EXPECT_EQ(first_difference(sorted_lines(got.out), sorted_lines(expect.out)), "") << file << " " << int(c);
            auto again = office::arrow_reader::open(sgcl::string(path));
            ASSERT_TRUE(again);
            EXPECT_EQ(again->metadata().find(sgcl::string("made.by"))->second, "sgcl");
            EXPECT_EQ(first_difference(sorted_lines(dump(*again)), sorted_lines(normalized(expect.out))), "");
        }
    }
}

namespace {
    struct point {
        int32_t x = 0;
        double y = 0;
        void describe(sgcl::field_list& f) {
            f.add("x", x);
            f.add("y", y);
        }
    };

    struct row {
        int64_t id = 0;
        sgcl::string name;
        sgcl::optional<double> score;
        bool flag = false;
        sgcl::time::datetime at;
        sgcl::vector<int32_t> values;
        point where;
        sgcl::map<sgcl::string, int64_t> counts;
        sgcl::vector<std::byte> raw;
        uint8_t small = 0;

        void describe(sgcl::field_list& f) {
            f.add("id", id);
            f.add("name", name);
            f.add("score", score);
            f.add("flag", flag);
            f.add("at", at);
            f.add("values", values);
            f.add("where", where);
            f.add("counts", counts);
            f.add("raw", raw);
            f.add("small", small);
        }
    };

    sgcl::vector<row> rows(int n) {
        sgcl::vector<row> v;
        for (int i = 0; i < n; ++i) {
            row r;
            r.id = i * 1000000007LL;
            r.name = sgcl::string("row " + std::to_string(i));
            if (i % 2) r.score = i * 0.5;
            r.flag = i % 3 == 0;
            r.at = sgcl::time::datetime::from_unix_micro(1704067200000000LL + i, sgcl::time::zone::utc());
            for (int k = 0; k < i % 4; ++k) r.values.push_back(k * i);
            r.where = {i, i * 0.25};
            if (i % 2) r.counts.insert_or_assign(sgcl::string("c"), i);
            r.raw.push_back(std::byte(i));
            r.small = uint8_t(i);
            v.push_back(r);
        }
        return v;
    }
}

TEST(OfficeArrow, TypedBatches) {
    auto data = rows(10);
    auto b = office::record_batch::of(data);
    ASSERT_TRUE(b) << b.error().message();
    EXPECT_EQ(b->rows(), 10u);
    ASSERT_EQ(b->column_count(), 10u);
    EXPECT_EQ(b->schema()[0].type, office::arrow_type::int64);
    EXPECT_EQ(b->schema()[2].type, office::arrow_type::float64);
    EXPECT_TRUE(b->schema()[2].nullable);
    EXPECT_EQ(b->schema()[4].type, office::arrow_type::timestamp);
    EXPECT_EQ(b->schema()[5].type, office::arrow_type::list);
    EXPECT_EQ(b->schema()[6].type, office::arrow_type::struct_);
    EXPECT_EQ(b->schema()[7].type, office::arrow_type::map);
    EXPECT_EQ(b->schema()[8].type, office::arrow_type::binary);
    EXPECT_EQ(b->schema()[9].type, office::arrow_type::uint8);
    size_t n = 0;
    for (auto& r : b->rows_as<row>()) {
        ASSERT_TRUE(r) << r.error().message();
        EXPECT_EQ(r->id, data[n].id);
        EXPECT_EQ(r->name, data[n].name);
        EXPECT_EQ(r->score, data[n].score);
        EXPECT_EQ(r->flag, data[n].flag);
        EXPECT_EQ(r->at, data[n].at);
        EXPECT_EQ(r->values, data[n].values);
        EXPECT_EQ(r->where.y, data[n].where.y);
        EXPECT_EQ(r->counts, data[n].counts);
        EXPECT_EQ(r->raw, data[n].raw);
        EXPECT_EQ(r->small, data[n].small);
        ++n;
    }
    EXPECT_EQ(n, 10u);
    // through a file and back, and through a view of two columns
    sgcl::io::buffer out;
    auto w = office::arrow_writer::create(out, b->schema());
    ASSERT_TRUE(w);
    ASSERT_TRUE(w->write(*b));
    ASSERT_TRUE(w->close());
    auto r = office::arrow_reader::from_bytes(out.data());
    ASSERT_TRUE(r) << r.error().message();
    auto back = r->batch(0);
    ASSERT_TRUE(back);
    EXPECT_EQ(back->column(7)->to_json(1)->to_string(), "{\"c\":1}");
    auto view = sgcl::mapper_view<point>({{"y", &point::y}});
    sgcl::vector<point> pts;
    pts.push_back({1, 2.5});
    auto pb = office::record_batch::of(pts, view);
    ASSERT_TRUE(pb);
    ASSERT_EQ(pb->column_count(), 1u);
    EXPECT_EQ(pb->schema()[0].name, "y");
    // a batch of another schema refused by a writer
    auto refused = w->write(*pb);
    ASSERT_FALSE(refused);
    sgcl::io::buffer o2;
    auto w2 = office::arrow_writer::create(o2, b->schema());
    EXPECT_FALSE(w2->write(*pb));
}

TEST(OfficeArrow, TypedBatchesReadByPyarrow) {
    SKIP_WITHOUT_PYTHON();
    sgcl_test::TempDir dir("office-arrow");
    auto path = (dir.path() / "typed.arrow").string();
    auto b = office::record_batch::of(rows(3));
    ASSERT_TRUE(b);
    auto w = office::arrow_writer::create(sgcl::string(path), b->schema());
    ASSERT_TRUE(w->write(*b));
    ASSERT_TRUE(w->close());
    auto schema = py("arrow_oracle.py", "schema " + q(path));
    ASSERT_EQ(schema.code, 0) << schema.out;
    EXPECT_EQ(schema.out, "id\tint64\tFalse\nname\tstring\tFalse\nscore\tdouble\tTrue\nflag\tbool\tFalse\nat\ttimestamp[us, tz=UTC]\tFalse\n"
                          "values\tlist<item: int32 not null>\tFalse\nwhere\tstruct<x: int32 not null, y: double not null>\tFalse\n"
                          "counts\tmap<string, int64>\tFalse\nraw\tbinary\tFalse\nsmall\tuint8\tFalse\n");
    auto cells = py("arrow_oracle.py", "dump " + q(path));
    ASSERT_EQ(cells.code, 0) << cells.out;
    EXPECT_NE(cells.out.find("0 1 1\t\"row 1\""), std::string::npos) << cells.out.substr(0, 500);
    EXPECT_NE(cells.out.find("0 2 6\t{\"x\":2,\"y\":0.5}"), std::string::npos);
    EXPECT_NE(cells.out.find("0 1 7\t{\"c\":1}"), std::string::npos);
}

// The edges: a stream of its schema alone, a batch of no row, refused bytes, the limits
TEST(OfficeArrow, TheEdges) {
    sgcl::vector<office::arrow_field> schema(1);
    schema[0].name = "x";
    schema[0].type = office::arrow_type::int32;
    sgcl::io::buffer out;
    auto w = office::arrow_writer::create(out, schema, {.file = false});
    ASSERT_TRUE(w);
    ASSERT_TRUE(w->close());
    EXPECT_TRUE(w->close());
    auto r = office::arrow_reader::from_bytes(out.data());
    ASSERT_TRUE(r) << r.error().message();
    EXPECT_EQ(r->schema()[0].name, "x");
    int n = 0;
    for (auto& b : r->batches()) {
        (void)b;
        ++n;
    }
    EXPECT_EQ(n, 0);
    // a zero-row batch, in a file
    sgcl::vector<point> none;
    auto empty = office::record_batch::of(none);
    ASSERT_TRUE(empty);
    EXPECT_EQ(empty->rows(), 0u);
    sgcl::io::buffer f;
    auto wf = office::arrow_writer::create(f, empty->schema());
    ASSERT_TRUE(wf->write(*empty));
    ASSERT_TRUE(wf->close());
    auto rf = office::arrow_reader::from_bytes(f.data());
    ASSERT_TRUE(rf);
    ASSERT_EQ(rf->batch_count(), 1u);
    EXPECT_EQ(rf->batch(0)->rows(), 0u);
    // refused: no format, a file without its end, a stream cut inside a message
    std::string junk = "not arrow at all";
    auto j = office::arrow_reader::from_bytes(bytes(junk));
    ASSERT_FALSE(j);
    auto fd = f.data();
    std::string file(reinterpret_cast<const char*>(fd.data()), fd.size());
    std::string cut = file.substr(0, file.size() - 3);
    EXPECT_FALSE(office::arrow_reader::from_bytes(bytes(cut)));
    auto od = out.data();
    std::string stream(reinterpret_cast<const char*>(od.data()), od.size());
    std::string half = stream.substr(0, stream.size() / 2);
    EXPECT_FALSE(office::arrow_reader::from_bytes(bytes(half)));
    // the limits: metadata, depth
    office::arrow_read_options small;
    small.max_metadata = 16;
    auto lm = office::arrow_reader::from_bytes(bytes(stream), small);
    ASSERT_FALSE(lm);
    office::arrow_read_options shallow;
    shallow.max_depth = 1;
    auto typed = office::record_batch::of(rows(1));
    sgcl::io::buffer deep;
    auto wd = office::arrow_writer::create(deep, typed->schema(), {.file = false});
    ASSERT_TRUE(wd->write(*typed));
    ASSERT_TRUE(wd->close());
    auto ld = office::arrow_reader::from_bytes(deep.data(), shallow);
    ASSERT_FALSE(ld);
    EXPECT_EQ(ld.error().why(), office::error::reason::limit_exceeded);
    auto missing = office::arrow_reader::open(sgcl::string("/no/such/file.arrow"));
    ASSERT_FALSE(missing);
    EXPECT_EQ(missing.error().why(), office::error::reason::io);
}

// A stream read holds one batch: the peak does not grow with the batches
// (batches of 1000 rows of an int64; one batch's body and nodes at a time,
// the batches let go as they are read): bound 64 a batch beyond the meter's resolution
TEST(OfficeArrow, StreamMemoryIsABatch) {
    auto gen = [](size_t n) {
        sgcl::vector<point> pts;
        for (int i = 0; i < 1000; ++i) pts.push_back({i, i * 0.5});
        auto b = office::record_batch::of(pts);
        sgcl::io::buffer out;
        auto w = office::arrow_writer::create(out, b->schema(), {.file = false});
        for (size_t k = 0; k < n; ++k) (void)w->write(*b);
        (void)w->close();
        auto d = out.data();
        return std::string(reinterpret_cast<const char*>(d.data()), d.size());
    };
    EXPECT_MEMORY_LINEAR(gen, [](const std::string& s) {
        sgcl::io::buffer in(bytes(s));
        auto r = office::arrow_reader::stream(in);
        uint64_t rows = 0;
        for (auto& b : r->batches()) rows += b->rows();
        return rows;
    }, memory_linearity::Options{.n = 20, .peak_per_unit = 512, .allocated_per_unit = 64 << 10, .which = memory_linearity::memory::unmanaged});
}

// The validation's vector loops (src/office/detail/arrow_simd.h) against
// their plain loops: every length up to 40, a descent or a value outside at
// every place, unaligned buffers, bounds at 0, 1, 2^31 and past it
TEST(OfficeArrow, ValidationLoopsAgreeWithThePlainOnes) {
    namespace simd = sgcl::office::detail::arrow_simd;
    auto check = [](auto zero) {
        using T = decltype(zero);
        for (uint64_t n = 0; n <= 40; ++n) {
            for (uint64_t bad = 0; bad <= n; ++bad) {
                std::vector<uint8_t> raw((n + 1) * sizeof(T) + 1);
                uint8_t* p = raw.data() + 1;   // unaligned
                for (uint64_t i = 0; i <= n; ++i) {
                    T v = T(i * 3);
                    if (i == bad + 1 && bad < n) v = T(i * 3 - 4);   // p[bad] > p[bad + 1]
                    std::memcpy(p + i * sizeof(T), &v, sizeof(T));
                }
                ASSERT_EQ(simd::first_descent<T>(p, n), simd::first_descent_scalar<T>(p, 0, n)) << sizeof(T) << " " << n << " " << bad;
                for (uint64_t size : {uint64_t(0), uint64_t(1), uint64_t(n * 3), uint64_t(1) << 31, uint64_t(1) << 40, ~uint64_t(0)}) {
                    for (uint64_t from = 0; from <= n && from < 3; ++from) {
                        ASSERT_EQ(simd::first_outside<T>(p, from, n, size), simd::first_outside_scalar<T>(p, from, n, size)) << n << " " << size;
                    }
                }
                // a negative value
                if (bad < n) {
                    T neg = T(-1);
                    std::memcpy(p + bad * sizeof(T), &neg, sizeof(T));
                    ASSERT_EQ(simd::first_outside<T>(p, 0, n, ~uint64_t(0)), bad);
                    ASSERT_EQ(simd::first_outside_scalar<T>(p, 0, n, ~uint64_t(0)), bad);
                }
            }
        }
    };
    check(int32_t());
    check(int64_t());
}

namespace {
    // A file the oracle writes (memoized by its arguments: the linearity
    // tests make their inputs again for every measured call)
    std::string oracle_file(const std::string& args, const std::string& name) {
        static std::map<std::string, std::string> made;
        if (auto it = made.find(args); it != made.end()) {
            return it->second;
        }
        static sgcl_test::TempDir dir("office-arrow-made");
        auto path = (dir.path() / name).string();
        auto r = py("arrow_oracle.py", args.substr(0, args.find(' ')) + " " + q(path) + args.substr(args.find(' ')));
        EXPECT_EQ(r.code, 0) << r.out;
        return made[args] = slurp(path);
    }

    size_t read_every_batch(const std::string& data) {
        auto r = office::arrow_reader::from_bytes(bytes(data));
        size_t rows = 0;
        if (!r) {
            return 0;
        }
        for (auto& b : r->batches()) {
            if (!b) {
                break;
            }
            rows += b->rows();
        }
        return rows;
    }
}

// Review c1-g14 C7: the file's footer listed a delta's block n times and the
// reader applied it n times (400 times a delta of 100 000 strings: 30 s,
// 13.6 GB). Now the dictionary blocks are taken in the file's order, each
// message once: a block listed again is refused, a delta's or a whole
// dictionary's (the file format has no replacement)
TEST(OfficeArrow, AFootersDictionaryBlocksOnce) {
    SKIP_WITHOUT_PYTHON();
    sgcl_test::TempDir dir("office-arrow");
    auto plain = (dir.path() / "deltas.arrow").string();
    ASSERT_EQ(py("arrow_oracle.py", "deltas " + q(plain) + " file 5").code, 0);
    auto good = office::arrow_reader::from_bytes(file_bytes(plain));
    ASSERT_TRUE(good) << good.error().message();
    auto last = good->batch(4);
    ASSERT_TRUE(last) << last.error().message();
    EXPECT_EQ(last->column(0)->dictionary().size(), 5u);   // the dictionary and its four deltas, once each
    for (int block : {0, 1}) {   // the first dictionary, a delta
        auto relisted = (dir.path() / ("relisted" + std::to_string(block) + ".arrow")).string();
        ASSERT_EQ(py("arrow_oracle.py", "relist " + q(plain) + " " + q(relisted) + " " + std::to_string(block) + " 3").code, 0);
        auto r = office::arrow_reader::from_bytes(file_bytes(relisted));
        ASSERT_FALSE(r) << block;
        EXPECT_EQ(r.error().why(), office::error::reason::corrupt) << r.error().message();
    }
}

// Review c1-g14 C8: every batch copied the reader's whole list of
// dictionaries (dictionary batches too), and each dictionary node and
// message searched every dictionary: a stream of one row of d dictionary
// columns cost d^2 words (40 000 columns: 12.6 GB). Now the batches read
// while no dictionary changes share one list, a node's and a message's
// dictionary found by a binary search: 4d columns cost about 4 times d
// (instructions counted; d^2, 16)
TEST(OfficeArrow, DictionaryColumnsCostTheirCount) {
    SKIP_WITHOUT_PYTHON();
    EXPECT_LINEAR([](size_t n) { return oracle_file("dictcols " + std::to_string(n), "dictcols" + std::to_string(n) + ".arrows"); }, read_every_batch,
                  linearity::Options{.n = 2000, .max_n = 8000, .repeats = 3});
    auto data = oracle_file("dictcols 300", "dictcols300.arrows");
    auto r = office::arrow_reader::from_bytes(bytes(data));
    ASSERT_TRUE(r) << r.error().message();
    for (auto& b : r->batches()) {
        ASSERT_TRUE(b) << b.error().message();
        ASSERT_EQ(b->column_count(), 300u);
        EXPECT_EQ(std::string(b->column(299)->dictionary().text(0).data(), 4), "x299");
    }
}

// C8's memory: a dictionary column costs its node, its dictionary batch
// (its message's bytes, its state) and its place in the one shared set
// (before: a copy of the whole set in every batch, dictionary batches too:
// d^2 words). Both kinds, counted in Debug, a column (n = 500 against 2000,
// 2026-10-31, review D8), by the steps of read_every_batch:
//   - the file, 332 B a column, copied into a managed vector by bytes()
//     (common.h): 349.5 B with its block's size class;
//   - from_bytes, the schema: the field and its dictionary's value field,
//     the dictionary indexes (fields, ids, the two binary-search indexes):
//     384.6 B managed, 73.7 B plain at the peak, 122.9 B plain allocated;
//   - the batches: the column's dictionary batch (its state, its node, its
//     buffers, its place in the shared set) and its node and root in the
//     record batch: 606.5 B managed, 40.6 B plain at the peak, 65.9 B
//     allocated.
// In all 1529.4 B allocated, the measure's 1529.4, and 1414.4 B of peak
// (the parts' peaks do not coincide). The bound for both, 1650, is the
// allocated sum and 8 % (a managed block counts what it allocated until the
// collection, its peak too, so the peak never passes the allocated bytes).
// When the bounds were 1100 and 1450 the measure was 854.7 and 1131.8 B;
// the copy of the input, managed since bytes() keeps its owner
// (7cb00b4a2, DESIGN 829; it was a slice of the std::string), added its
// 349.5-349.6 B to both (1204.2 and 1481.4 on ef05910dd), and DESIGN 886 the
// batches' and the schema's lists in managed memory, counted to the
// collection (1414.4 and 1529.4)
TEST(OfficeArrow, MemoryPerDictionaryColumn) {
    SKIP_WITHOUT_PYTHON();
    EXPECT_MEMORY_LINEAR([](size_t n) { return oracle_file("dictcols " + std::to_string(n), "dictcols" + std::to_string(n) + ".arrows"); }, read_every_batch,
                         memory_linearity::Options{.n = 500, .peak_per_unit = 1650, .allocated_per_unit = 1650});
}

// Review c1-g14 M1: each delta copied the whole dictionary (10 000 deltas of
// one string: 0.18 s, 40 000: 2.56 s). Now a delta is appended to a store
// with room (doubled when it runs out), the earlier batches keeping their
// prefix: 4n deltas cost about 4 times n (instructions counted). Every batch
// reads its own dictionary's length
TEST(OfficeArrow, DeltasCostTheirBytes) {
    SKIP_WITHOUT_PYTHON();
    EXPECT_LINEAR([](size_t n) { return oracle_file("deltas stream " + std::to_string(n), "deltas" + std::to_string(n) + ".arrows"); }, read_every_batch,
                  linearity::Options{.n = 2000, .max_n = 8000, .repeats = 3});
    auto data = oracle_file("deltas stream 100", "deltas100.arrows");
    auto r = office::arrow_reader::from_bytes(bytes(data));
    ASSERT_TRUE(r) << r.error().message();
    sgcl::vector<office::record_batch> kept;
    for (auto& b : r->batches()) {
        ASSERT_TRUE(b) << b.error().message();
        kept.push_back(*b);
    }
    ASSERT_EQ(kept.size(), 100u);
    for (size_t i = 0; i < kept.size(); ++i) {
        auto d = kept[i].column(0)->dictionary();
        ASSERT_EQ(d.size(), i + 1) << i;   // its own prefix, after the deltas that came later
        auto v = d.text(i);
        EXPECT_EQ(std::string(v.data(), v.size()), "v" + std::to_string(i));
        EXPECT_EQ(kept[i].column(0)->int32s()[0], int32_t(i));
    }
    EXPECT_EQ(normalized(dump(*office::arrow_reader::from_bytes(bytes(data)))), normalized(py("arrow_oracle.py", "dump " + q([&] {
        static sgcl_test::TempDir d2("office-arrow");
        auto path = (d2.path() / "deltas100.arrows").string();
        put(path, data);
        return path;
    }())).out));
}

// Re-review R2: a delta was appended into the store an earlier batch's
// dictionary views, its first bits ORed into the byte that holds that
// dictionary's last ones (an atomic RMW beside a reading thread's plain
// loads: a data race). Now no byte an earlier batch's dictionary views is
// written: every batch's dictionary bytes (validity, values, data) as they
// were when it was read stay so after the deltas after it. pyarrow's
// streams: a dictionary of strings and one of booleans, both with nulls, a
// delta (a value or a null) before each batch; the cells are pyarrow's
TEST(OfficeArrow, ADeltaLeavesEarlierBatchesBytes) {
    SKIP_WITHOUT_PYTHON();
    auto bytes_of = [](const office::arrow_column& d) {
        const auto& s = office::detail::ArrowAccess::state(d);
        const auto& n = s.batch->nodes[s.node];
        std::vector<uint8_t> v;
        for (const auto& b : {n.validity, n.b1, n.b2}) {
            v.insert(v.end(), b.p, b.p + b.n);
        }
        return v;
    };
    for (std::string kind : {"string", "bool"}) {
        sgcl_test::TempDir dir("office-arrow");
        auto path = (dir.path() / ("nulldeltas-" + kind + ".arrows")).string();
        ASSERT_EQ(py("arrow_oracle.py", "nulldeltas " + q(path) + " " + kind).code, 0);
        auto data = slurp(path);
        auto r = office::arrow_reader::from_bytes(bytes(data));
        ASSERT_TRUE(r) << r.error().message();
        sgcl::vector<office::record_batch> kept;
        std::vector<std::vector<uint8_t>> seen;
        for (auto& b : r->batches()) {
            ASSERT_TRUE(b) << b.error().message();
            auto c = b->column(0);
            ASSERT_TRUE(c) << c.error().message();
            seen.push_back(bytes_of(c->dictionary()));
            kept.push_back(*b);
        }
        ASSERT_EQ(kept.size(), 11u) << kind;
        for (size_t i = 0; i < kept.size(); ++i) {
            auto d = kept[i].column(0)->dictionary();
            EXPECT_EQ(d.size(), i + 3) << kind << " " << i;
            EXPECT_EQ(bytes_of(d), seen[i]) << kind << ": batch " << i << "'s dictionary written by a later delta";
            EXPECT_TRUE(d.is_null(1)) << kind << " " << i;
        }
        EXPECT_EQ(normalized(dump(*office::arrow_reader::from_bytes(bytes(data)))), normalized(py("arrow_oracle.py", "dump " + q(path)).out)) << kind;
    }
}

// R2's copies: a delta that would change the byte holding the last bits of
// a dictionary a batch holds (a null there, the bits past the values kept
// set) takes a copy of the bitmap; the copies are held to 8 times the bytes
// read (1 MiB more), so that deltas of a null each, a batch between, over a
// dictionary of 131 073 values (a 16 KB bitmap copied 7 deltas in 8: 28 MB
// from a stream of 820 KB) are refused (limit_exceeded) and not let grow with
// the deltas times the dictionary; 100 such deltas over 1025 values are read,
// their cells pyarrow's (the old code wrote the shared byte and copied nothing)
TEST(OfficeArrow, DeltaBitmapCopiesHeldToTheBytesRead) {
    SKIP_WITHOUT_PYTHON();
    auto flood = oracle_file("nullflood 131073 2000", "flood.arrows");
    auto r = office::arrow_reader::from_bytes(bytes(flood));
    ASSERT_TRUE(r) << r.error().message();
    size_t batches = 0;
    std::optional<office::error> refused;
    for (auto& b : r->batches()) {
        if (!b) {
            refused = b.error();
            break;
        }
        ++batches;
    }
    ASSERT_TRUE(refused) << batches << " batches read";
    EXPECT_EQ(refused->why(), office::error::reason::limit_exceeded) << refused->message();
    EXPECT_GT(batches, 100u);   // the copies a delta's bitmap: refused only past the bytes read
    sgcl_test::TempDir dir("office-arrow");
    auto path = (dir.path() / "small.arrows").string();
    ASSERT_EQ(py("arrow_oracle.py", "nullflood " + q(path) + " 1025 100").code, 0);
    auto small = slurp(path);
    auto all = dump(*office::arrow_reader::from_bytes(bytes(small)));
    EXPECT_EQ(all.find("error"), std::string::npos) << all.substr(0, 200);
    EXPECT_EQ(normalized(all), normalized(py("arrow_oracle.py", "dump " + q(path)).out));
}

// Re-review R5: the footer's record batch blocks could be listed again,
// each listing read and decompressed again (a 49 KB file listing one zstd
// block 2000 times: 64 GB made, 8.45 s). Now every block, a batch's or a
// dictionary's, is held inside the file and apart from the others when the
// file is opened (a block listed again, or one inside another: corrupt),
// and its message inside its block: the file whose batch block is listed
// 50 times more costs no more than the plain one (instructions counted, open
// and every batch read: 79 511 against 441 385, refused at open; on the old
// code 18 245 285 against 431 572)
TEST(OfficeArrow, AFootersBatchBlocksOnce) {
    SKIP_WITHOUT_PYTHON();
    sgcl_test::TempDir dir("office-arrow");
    auto plain = (dir.path() / "plain.arrow").string();
    auto relisted = (dir.path() / "relisted.arrow").string();
    auto crossed = (dir.path() / "crossed.arrow").string();
    ASSERT_EQ(py("arrow_oracle.py", "write " + q(plain) + " file zstd 1000").code, 0);
    ASSERT_EQ(py("arrow_oracle.py", "relistbatch " + q(plain) + " " + q(relisted) + " 0 50").code, 0);
    ASSERT_EQ(py("arrow_oracle.py", "crosslist " + q(plain) + " " + q(crossed)).code, 0);
    auto read_all = [](const sgcl::vector<std::byte>& data) -> std::optional<office::error> {
        auto r = office::arrow_reader::from_bytes(data);
        if (!r) {
            return r.error();
        }
        for (auto& b : r->batches()) {
            if (!b) {
                return b.error();
            }
            for (size_t c = 0; c < b->column_count(); ++c) {
                if (auto col = b->column(c); !col) {
                    return col.error();
                }
            }
        }
        return std::nullopt;
    };
    auto p = file_bytes(plain), l = file_bytes(relisted), x = file_bytes(crossed);
    ASSERT_FALSE(read_all(p));
    for (auto* bad : {&l, &x}) {
        auto e = read_all(*bad);
        ASSERT_TRUE(e) << "a relisted block read";
        EXPECT_EQ(e->why(), office::error::reason::corrupt) << e->message();
    }
    linearity::InstructionCounter counter;
    uint64_t probe = 0;
    if (!counter.read(probe)) {
        GTEST_SKIP() << "no instruction counter: the refusals above are the test here";
    }
    auto work = [&](const sgcl::vector<std::byte>& data) {
        uint64_t least = UINT64_MAX;
        for (int k = 0; k < 3; ++k) {
            uint64_t a = 0, b = 0;
            counter.read(a);
            (void)read_all(data);
            counter.read(b);
            least = std::min(least, b - a);
        }
        return least;
    };
    (void)work(p);   // warm (pitfall 21)
    uint64_t once = work(p), listed = work(l);
    RecordProperty("plain", std::to_string(once));
    RecordProperty("relisted", std::to_string(listed));
    EXPECT_LE(double(listed), 2.0 * double(once)) << "plain " << once << ", relisted 50 times " << listed << " instructions";
}

// R5's second half, office fix 3: a message's buffers, decompressed, are
// held to arrow_read_options::max_ratio (2^15) times the message's bytes,
// 64 KiB a message at least, and to max_body (2^34) whatever the ratio.
// The default ratio was 1000, which refused what pyarrow writes of zeros
// and nulls with Zstandard (a wrong result): pyarrow 26's batches measured
// (uncompressed body / message bytes, zstd at its default level) reach
// 2521x (64 Ki zeros, feather's batch), 18 725x (1 Mi zeros, a dataset's
// row group), 27 594x (4 Mi), 32 388x (64 Mi); 50 null int64 columns 4088x
// (64 Ki rows), 23 011x (1 Mi); LZ4 at most 243x. A Zstandard frame makes
// at most 2^15 times its bytes (an RLE block of 4 bytes makes 128 KiB), so
// these files read with the defaults; a reader that lowers max_ratio still
// refuses them (on the old code the 4 Mi zeros were refused by default)
TEST(OfficeArrow, PyarrowsZerosAndNullsRead) {
    SKIP_WITHOUT_PYTHON();
    auto zeros = oracle_file("zeros 4194304 zstd", "zeros4m.arrow");
    auto r = office::arrow_reader::from_bytes(bytes(zeros));
    ASSERT_TRUE(r) << r.error().message();
    auto b = r->batch(0);
    ASSERT_TRUE(b) << b.error().message();
    EXPECT_EQ(b->rows(), 4194304u);
    EXPECT_EQ(b->column(0)->int64s()[4194303], 0);
    int made = 0;
    for (const char* args : {"nulls 50 65536 zstd", "nulls 1 1048576 zstd", "nulls 50 65536 lz4"}) {
        auto data = oracle_file(args, "nulls" + std::to_string(made++) + ".arrow");
        auto n = office::arrow_reader::from_bytes(bytes(data));
        ASSERT_TRUE(n) << args << ": " << n.error().message();
        auto nb = n->batch(0);
        ASSERT_TRUE(nb) << args << ": " << nb.error().message();
        auto last = nb->column(nb->column_count() - 1);
        ASSERT_TRUE(last);
        EXPECT_EQ(last->size(), nb->rows());
        EXPECT_TRUE(last->is_null(nb->rows() - 1)) << args;
    }
    auto small = oracle_file("zeros 8192 zstd", "zeros8k.arrow");
    auto s = office::arrow_reader::from_bytes(bytes(small));
    ASSERT_TRUE(s);
    auto sb = s->batch(0);
    ASSERT_TRUE(sb) << sb.error().message();
    EXPECT_EQ(sb->rows(), 8192u);
    office::arrow_read_options lowered;
    lowered.max_ratio = 1000;
    auto again = office::arrow_reader::from_bytes(bytes(zeros), lowered);
    ASSERT_TRUE(again);
    auto refused = again->batch(0);
    ASSERT_FALSE(refused) << zeros.size() << " bytes read as " << refused->rows() << " rows";
    EXPECT_EQ(refused.error().why(), office::error::reason::limit_exceeded) << refused.error().message();
}

// Office fix 3, the bound kept: Zstandard frames made by hand of RLE blocks
// (4 bytes for 128 KiB of zeros, the most a frame makes) in place of
// pyarrow's frames of random values. A batch of one 64-row column whose
// frame makes 16 MiB (about 28 000 times its bytes) is read, its values
// zeros (pyarrow reads it alike: the frames are valid); three columns of
// 32 Ki rows whose frames make 8 GiB each (24 GiB from 787 KB, under 2^15
// times) pass max_body (2^34) together and are refused before anything is
// made: the lengths the buffers declare are added up first (before, the
// first two were made, 16 GiB, before the third was refused), the refusal
// costing under 2 instructions a byte of the file (counted, printed and the
// test's property "refusal": 357 000 to 459 000 for 787 274 bytes, opened and the
// batch refused, in Release and under -fsanitize=undefined alike, the
// process's count under load), times sanitizer::work_factor under a
// sanitizer; a frame declaring 1.5
// times what it makes, past 2^15 times the message's bytes, is refused the
// same way
TEST(OfficeArrow, ABombIsRefusedBeforeItIsMade) {
    SKIP_WITHOUT_PYTHON();
    auto honest = oracle_file("rlebomb 1 64 1", "rle1.arrow");
    auto h = office::arrow_reader::from_bytes(bytes(honest));
    ASSERT_TRUE(h) << h.error().message();
    auto hb = h->batch(0);
    ASSERT_TRUE(hb) << hb.error().message();
    EXPECT_EQ(hb->rows(), 64u);
    EXPECT_EQ(hb->column(0)->int64s()[63], 0);
    auto bomb = oracle_file("rlebomb 3 32768 1", "rle3.arrow");
    auto lie = oracle_file("rlebomb 1 4096 1.5", "rlelie.arrow");
    for (auto* data : {&bomb, &lie}) {
        auto r = office::arrow_reader::from_bytes(bytes(*data));
        ASSERT_TRUE(r) << r.error().message();
        auto b = r->batch(0);
        ASSERT_FALSE(b) << data->size() << " bytes read as " << b->rows() << " rows";
        EXPECT_EQ(b.error().why(), office::error::reason::limit_exceeded) << b.error().message();
    }
    linearity::InstructionCounter counter;
    uint64_t probe = 0;
    if (!counter.read(probe)) {
        GTEST_SKIP() << "no instruction counter: the refusals above are the test here";
    }
    auto refusal = [&](const std::string& data) {
        uint64_t least = UINT64_MAX;
        for (int k = 0; k < 3; ++k) {
            uint64_t a = 0, b = 0;
            counter.read(a);
            auto r = office::arrow_reader::from_bytes(bytes(data));
            (void)r->batch(0);
            counter.read(b);
            least = std::min(least, b - a);
        }
        return least;
    };
    (void)refusal(bomb);   // warm (pitfall 21)
    uint64_t work = refusal(bomb);
    RecordProperty("refusal", std::to_string(work));
    std::printf("arrow bomb: refused in %llu instructions for %zu bytes\n", (unsigned long long)work, bomb.size());
    EXPECT_LE(double(work), 2.0 * double(bomb.size()) * sanitizer::work_factor) << work << " instructions for " << bomb.size() << " bytes";
}

// Review c1-g14 M5: every column's values were checked when the batch was
// read, read or not (the numbers case paid for a string column it never
// read). Now a column's values are checked the first time it is taken (its
// buffers' sizes when the batch is read): a batch whose string column's
// offsets decrease is read, its int64 column taken and read, the string
// column refused when taken, a typed read refused. Re-review R1: the
// refusal is an error value (error::reason::corrupt; it threw
// std::out_of_range, an exception from input data), every time it is
// taken, by its index or its name; an index past the columns stays the
// caller's (std::out_of_range)
TEST(OfficeArrow, AColumnIsCheckedWhenTaken) {
    SKIP_WITHOUT_PYTHON();
    auto data = oracle_file("badoffsets ", "bad.arrows");
    auto r = office::arrow_reader::from_bytes(bytes(data));
    ASSERT_TRUE(r) << r.error().message();
    for (auto& b : r->batches()) {
        ASSERT_TRUE(b) << b.error().message();
        auto n = b->column(0)->int64s();
        ASSERT_EQ(n.size(), 3u);
        EXPECT_EQ(n[2], 3);
        for (int k = 0; k < 2; ++k) {   // every time
            auto c = b->column(1);
            ASSERT_FALSE(c);
            EXPECT_EQ(c.error().why(), office::error::reason::corrupt) << c.error().message();
        }
        auto named = b->column(sgcl::string("s"));
        ASSERT_FALSE(named);
        EXPECT_EQ(named.error().why(), office::error::reason::corrupt);
        EXPECT_THROW((void)b->column(2), std::out_of_range);
        struct both {
            int64_t n = 0;
            sgcl::string s;
            void describe(sgcl::field_list& f) {
                f.add("n", n);
                f.add("s", s);
            }
        };
        for (auto& row : b->rows_as<both>()) {
            ASSERT_FALSE(row);
            EXPECT_EQ(row.error().why(), office::error::reason::corrupt);
            break;
        }
    }
}

// Re-review R1, the reads of a batch read without validate_offsets (the
// offsets' order never checked whole): no exception from the data either.
// The string column of offsets 0 5 2 6 over "abcdef" is taken; text(i) and
// bytes(i) of the value whose offsets decrease (5 2) give it empty (they
// threw std::out_of_range), the others theirs ("abcde", "cdef"); to_json
// the same; texts() refuses the column as an error value (it threw)
TEST(OfficeArrow, UncheckedOffsetsReadWithoutThrowing) {
    SKIP_WITHOUT_PYTHON();
    office::arrow_read_options unchecked;
    unchecked.validate_offsets = false;
    auto data = oracle_file("badoffsets ", "bad.arrows");   // named: the reader views it (pitfall 1)
    auto r = office::arrow_reader::from_bytes(bytes(data), unchecked);
    ASSERT_TRUE(r) << r.error().message();
    int seen = 0;
    for (auto& b : r->batches()) {
        ASSERT_TRUE(b) << b.error().message();
        auto col = b->column(1);   // its first and last offsets inside its data: taken
        ASSERT_TRUE(col) << col.error().message();
        auto v0 = col->text(0), v1 = col->text(1), v2 = col->text(2);
        EXPECT_EQ(std::string_view(v0.data(), v0.size()), "abcde");
        EXPECT_EQ(v1.size(), 0u);
        EXPECT_EQ(std::string_view(v2.data(), v2.size()), "cdef");
        EXPECT_EQ(col->bytes(1).size(), 0u);
        auto j = col->to_json(1);
        ASSERT_TRUE(j);
        EXPECT_EQ(j->to_string(), "\"\"");
        auto all = col->texts();
        ASSERT_FALSE(all);
        EXPECT_EQ(all.error().why(), office::error::reason::corrupt) << all.error().message();
        EXPECT_THROW((void)col->text(3), std::out_of_range);   // a row past the column: the caller's
        ++seen;
    }
    EXPECT_EQ(seen, 1);
}

// Final review c1-g14 (code note, undefined behaviour): range(i) of a
// large_list_view added a null slot's offset and size as int64s, which the
// column check never reads (valid slots alone), so crafted values overflowed
// (signed overflow: UB). The oracle writes [1, 2], two nulls of offset 1 and
// INT64_MAX with size INT64_MAX, and [3] over the items 1 2 3: the nulls have
// no items, {0, 0} (the spec: a null slot's offset and size are undefined),
// the valid rows theirs, {0, 2} and {2, 3}; read with or without
// validate_offsets. On the old arrow_column.cpp compiled with -ftrapv the
// test stops at range(1) (trap); without it the wrapped sums happened to
// give {0, 0} too
TEST(OfficeArrow, NullListViewSlotsOfAnyOffsetAndSize) {
    SKIP_WITHOUT_PYTHON();
    auto data = oracle_file("nullviews ", "nullviews.arrows");   // named: the reader views it (pitfall 1)
    for (bool validate : {true, false}) {
        office::arrow_read_options o;
        o.validate_offsets = validate;
        auto r = office::arrow_reader::from_bytes(bytes(data), o);
        ASSERT_TRUE(r) << r.error().message();
        int seen = 0;
        for (auto& b : r->batches()) {
            ASSERT_TRUE(b) << b.error().message();
            auto col = b->column(0);
            ASSERT_TRUE(col) << col.error().message();
            ASSERT_EQ(col->size(), 4u);
            using range = std::pair<uint64_t, uint64_t>;
            auto at = [&](uint64_t i) {
                auto [a, e] = col->range(i);
                return range{a, e};
            };
            EXPECT_EQ(at(0), range(0, 2));
            EXPECT_EQ(at(1), range(0, 0));
            EXPECT_EQ(at(2), range(0, 0));
            EXPECT_EQ(at(3), range(2, 3));
            EXPECT_TRUE(col->is_null(1));
            EXPECT_TRUE(col->is_null(2));
            auto j0 = col->to_json(0), j1 = col->to_json(1), j3 = col->to_json(3);
            ASSERT_TRUE(j0 && j1 && j3);
            EXPECT_EQ(j0->to_string(), "[1,2]");
            EXPECT_EQ(j1->to_string(), "null");
            EXPECT_EQ(j3->to_string(), "[3]");
            ++seen;
        }
        EXPECT_EQ(seen, 1);
    }
}

// Merge-prep check c1-g14 (undefined behaviour): a dictionary delta's
// offsets were moved on by the dictionary's end as int64s, and a delta read
// without validate_offsets holds any middle offset (its first and last are
// checked), so the sum overflowed (signed overflow). The oracle writes the
// large_utf8 dictionary ["xx", "yyy"] and the delta ["a", "bb", "ccc"]
// whose offsets 0 1 3 6 have the 3 replaced by INT64_MAX - 2 (pyarrow
// itself refuses the stream: "offset for slot 2 out of bounds"). Validated,
// the delta is refused (offsets that decrease); unvalidated, it is added
// modulo 2^64: the merged offsets 0 2 5 6 (2^63 + 2, as an int64 negative)
// 11 over "xxyyyabbccc", so values 0 to 2 are "xx" "yyy" "a" and 3 and 4,
// whose offsets decrease or leave the data, are empty (text(i)'s rule for
// unvalidated offsets), to_json "" for them through the indices, and the
// dictionary's texts() refused as corrupt. On the old arrow_read.cpp
// compiled with -ftrapv the test traps when the delta is applied
TEST(OfficeArrow, DeltaOffsetsOfAnyValueUnvalidated) {
    SKIP_WITHOUT_PYTHON();
    auto data = oracle_file("deltaovf ", "deltaovf.arrows");   // named: the reader views it (pitfall 1)
    {
        auto r = office::arrow_reader::from_bytes(bytes(data));
        ASSERT_TRUE(r) << r.error().message();
        int good = 0, refused = 0;
        for (auto& b : r->batches()) {
            if (b) {
                ++good;
            } else {
                EXPECT_EQ(b.error().why(), office::error::reason::corrupt) << b.error().message();
                ++refused;
                break;
            }
        }
        EXPECT_EQ(good, 1);
        EXPECT_EQ(refused, 1);
    }
    office::arrow_read_options unchecked;
    unchecked.validate_offsets = false;
    auto r = office::arrow_reader::from_bytes(bytes(data), unchecked);
    ASSERT_TRUE(r) << r.error().message();
    std::vector<std::vector<std::string>> seen;
    std::vector<std::string> json;
    for (auto& b : r->batches()) {
        ASSERT_TRUE(b) << b.error().message();
        auto col = b->column(0);
        ASSERT_TRUE(col) << col.error().message();
        auto d = col->dictionary();
        std::vector<std::string> texts;
        for (uint64_t i = 0; i < d.size(); ++i) {
            auto t = d.text(i);
            texts.emplace_back(t.data(), t.size());
        }
        seen.push_back(texts);
        if (seen.size() == 2) {
            for (uint64_t i = 0; i < col->size(); ++i) {
                auto j = col->to_json(i);
                ASSERT_TRUE(j) << j.error().message();
                json.push_back(std::string(j->to_string().as_string_view()));
            }
            auto all = d.texts();
            ASSERT_FALSE(all);
            EXPECT_EQ(all.error().why(), office::error::reason::corrupt) << all.error().message();
        }
    }
    ASSERT_EQ(seen.size(), 2u);
    EXPECT_EQ(seen[0], (std::vector<std::string>{"xx", "yyy"}));
    EXPECT_EQ(seen[1], (std::vector<std::string>{"xx", "yyy", "a", "", ""}));
    EXPECT_EQ(json, (std::vector<std::string>{"\"xx\"", "\"yyy\"", "\"a\"", "\"\"", "\"\""}));
}

// Re-review R6: rows_as checked every column's values on every row (a load
// a column a row; the check itself runs once). Now once a batch, before its
// rows: a type of no fields read from a batch of 1024 columns costs about
// what it costs from one of 1 column, the same 2000 rows (instructions
// counted, the batch's read taken off: 846 964 against 650 766; on the old
// code 80 609 118 against 772 563)
TEST(OfficeArrow, RowsAsChecksABatchOnce) {
    SKIP_WITHOUT_PYTHON();
    struct nothing {
        void describe(sgcl::field_list&) {
        }
    };
    auto narrow = oracle_file("wide 1 2000", "wide1.arrows");
    auto wide = oracle_file("wide 1024 2000", "wide1024.arrows");
    auto rows = [](const std::string& data) {
        auto r = office::arrow_reader::from_bytes(bytes(data));
        size_t n = 0;
        for (auto& b : r->batches()) {
            for (auto& v : b->rows_as<nothing>()) {
                n += v ? 1 : 0;
            }
        }
        return n;
    };
    ASSERT_EQ(rows(narrow), 2000u);
    ASSERT_EQ(rows(wide), 2000u);
    linearity::InstructionCounter counter;
    uint64_t probe = 0;
    if (!counter.read(probe)) {
        GTEST_SKIP() << "no instruction counter: the work cannot be counted here";
    }
    // the rows read alone: the batch read (its 1024 nodes) measured apart and taken off
    auto work = [&](const std::string& data, bool read_rows) {
        uint64_t least = UINT64_MAX;
        for (int k = 0; k < 3; ++k) {
            uint64_t a = 0, b = 0;
            counter.read(a);
            auto r = office::arrow_reader::from_bytes(bytes(data));
            for (auto& batch : r->batches()) {
                if (read_rows) {
                    for (auto& v : batch->rows_as<nothing>()) {
                        (void)v;
                    }
                }
            }
            counter.read(b);
            least = std::min(least, b - a);
        }
        return least;
    };
    (void)work(wide, true);   // warm (pitfall 21)
    // The count is the process's (the collector's threads included): the
    // collector stands parked while it counts, so that a collection of the
    // batches' managed tables (their nodes, DESIGN 886) falling into one
    // side does not count as the rows' work
    collector::force_collect(true);
    collector::stepper parked(true);
    parked.advance_to(collector::stepper::phase::start);
    double one = double(work(narrow, true)) - double(work(narrow, false));
    double many = double(work(wide, true)) - double(work(wide, false));
    parked.finish_cycle();
    RecordProperty("one", std::to_string(int64_t(one)));
    RecordProperty("many", std::to_string(int64_t(many)));
    EXPECT_LE(many, 2.0 * one + 200000) << "rows of 1 column " << one << ", of 1024 columns " << many << " instructions";
}

// An empty writer is refused at the call with the writer's own message
// (DESIGN 782; on afb81e1d0 the empty value's logic_error)
TEST(OfficeArrow, AnEmptyWriterIsRefusedAtTheCall) {
    sgcl::vector<office::arrow_field> schema;
    schema.push_back(office::arrow_field{.name = "n"});
    try {
        (void)office::arrow_writer::create(sgcl::io::writer{}, schema);
        ADD_FAILURE() << "nothing thrown";
    } catch (const std::invalid_argument& e) {
        EXPECT_STREQ(e.what(), "sgcl::office::arrow_writer: an empty writer");
    }
    EXPECT_THROW((void)office::arrow_writer::create(sgcl::io::writer{}, sgcl::vector<office::arrow_field>{}), std::invalid_argument);
}

// An empty reader is refused at the call with the reader's own message
// (DESIGN 782; on 3877f085c the empty value's logic_error)
TEST(OfficeArrow, AnEmptyReaderIsRefusedAtTheCall) {
    try {
        (void)office::arrow_reader::stream(sgcl::io::reader{});
        ADD_FAILURE() << "nothing thrown";
    } catch (const std::invalid_argument& e) {
        EXPECT_STREQ(e.what(), "sgcl::office::arrow_reader: an empty reader");
    }
}

// Office fix 3, found by the arrow_read fuzz run: a decimal's text spelled
// out every place of its scale (Schema.fbs bounds neither precision nor
// scale): a 13 KB input of a decimal256 column of scale near 2^31 made a
// 770 MB text a value, 3 GB for its 4 rows; and a scale under -64 lost its
// zeros past 64 (a wrong value). Past 76 places (more than a decimal256
// has digits) or 64 zeros the text is now the scientific form Python's
// str(Decimal) writes (the General Decimal Arithmetic's to-scientific-
// string), a few bytes whatever the scale; at 76 places and 64 zeros it
// stays plain, as Python's format(d, "f") writes it (pyarrow writes the
// columns; the expected texts are Python's)
TEST(OfficeArrow, ADecimalsTextIsBoundedWhateverItsScale) {
    SKIP_WITHOUT_PYTHON();
    sgcl_test::TempDir dir("office-arrow");
    auto path = (dir.path() / "bigscale.arrows").string();
    auto made = py("arrow_oracle.py", "bigscale " + q(path));
    ASSERT_EQ(made.code, 0) << made.out;
    auto data = slurp(path);
    auto r = office::arrow_reader::from_bytes(bytes(data));
    ASSERT_TRUE(r) << r.error().message();
    std::optional<office::record_batch> b;   // a stream: its one batch
    for (auto& x : r->batches()) {
        ASSERT_TRUE(x) << x.error().message();
        b = *x;
    }
    ASSERT_TRUE(b);
    std::istringstream lines(made.out);
    std::string line;
    int checked = 0;
    while (std::getline(lines, line)) {
        size_t c = 0, row = 0;
        ASSERT_EQ(std::sscanf(line.c_str(), "%zu %zu", &c, &row), 2) << line;
        auto t1 = line.find('\t'), t2 = line.find('\t', t1 + 1);
        std::string scientific = line.substr(t1 + 1, t2 - t1 - 1), plain = line.substr(t2 + 1);
        int32_t scale = b->column(c)->field().scale;
        bool sci = scale > 76 || scale < -64;
        if (!sci && scientific[0] == '0') {
            continue;   // a zero's plain text is ours ("0" and the scale's zeros), not Python's
        }
        auto j = b->column(c)->to_json(row);
        ASSERT_TRUE(j) << line;
        EXPECT_EQ(j->to_string(), "\"" + (sci ? scientific : plain) + "\"") << "column " << c << " (scale " << scale << ") row " << row;
        EXPECT_LE(j->to_string().size(), sci ? 32u : 100u);
        ++checked;
    }
    EXPECT_EQ(checked, 19);
}

// Office fix 3: rows_as matched a record's entries to the columns by name
// with a scan of every column for every entry on every row (fields x
// columns a row). Now the entries are matched once a batch (a level's
// columns sorted by name; a row compares each entry's name with its
// column's): a type of 64 fields read from a batch of 1024 columns costs
// about what it costs from one of 64 (instructions counted, the batch's
// read taken off, the collector parked: 1024 columns 28 113 258 against 64
// columns 27 752 551; on the old code, not parked, 2 442 679 556 against
// 355 603 109), and 4 times the rows about 4 times the work (110 870 260
// for 8000 rows)
TEST(OfficeArrow, RowsAsMatchesFieldsOnceABatch) {
    SKIP_WITHOUT_PYTHON();
    struct many {
        int64_t v[64] = {};
        void describe(sgcl::field_list& f) {
            static const std::vector<std::string> names = [] {
                std::vector<std::string> n;
                for (int i = 0; i < 64; ++i) n.push_back("c" + std::to_string(i));
                return n;
            }();
            for (size_t i = 0; i < 64; ++i) {
                f.add(names[i].c_str(), v[i]);
            }
        }
    };
    auto narrow = oracle_file("wide 64 2000", "wide64.arrows");
    auto longer = oracle_file("wide 64 8000", "wide64x4.arrows");
    auto wide = oracle_file("wide 1024 2000", "wide1024.arrows");
    auto rows = [](const std::string& data) {
        auto r = office::arrow_reader::from_bytes(bytes(data));
        size_t n = 0;
        for (auto& b : r->batches()) {
            for (auto& v : b->rows_as<many>()) {
                n += v && v->v[63] == 0 ? 1 : 0;
            }
        }
        return n;
    };
    ASSERT_EQ(rows(narrow), 2000u);
    ASSERT_EQ(rows(longer), 8000u);
    ASSERT_EQ(rows(wide), 2000u);
    linearity::InstructionCounter counter;
    uint64_t probe = 0;
    if (!counter.read(probe)) {
        GTEST_SKIP() << "no instruction counter: the work cannot be counted here";
    }
    // the rows read alone: the batch read measured apart and taken off
    auto work = [&](const std::string& data, bool read_rows) {
        uint64_t least = UINT64_MAX;
        for (int k = 0; k < 3; ++k) {
            uint64_t a = 0, b = 0;
            counter.read(a);
            auto r = office::arrow_reader::from_bytes(bytes(data));
            for (auto& batch : r->batches()) {
                if (read_rows) {
                    for (auto& v : batch->rows_as<many>()) {
                        (void)v;
                    }
                }
            }
            counter.read(b);
            least = std::min(least, b - a);
        }
        return least;
    };
    (void)work(wide, true);   // warm (pitfall 21)
    // The count is the process's (the collector's threads included): the
    // collector stands parked while it counts, as in RowsAsChecksABatchOnce,
    // so that a collection of the batches' managed tables falling into one
    // side does not count as the rows' work
    collector::force_collect(true);
    collector::stepper parked(true);
    parked.advance_to(collector::stepper::phase::start);
    double one = double(work(narrow, true)) - double(work(narrow, false));
    double four = double(work(longer, true)) - double(work(longer, false));
    double columns = double(work(wide, true)) - double(work(wide, false));
    parked.finish_cycle();
    RecordProperty("rows_n", std::to_string(int64_t(one)));
    RecordProperty("rows_4n", std::to_string(int64_t(four)));
    RecordProperty("columns_1024", std::to_string(int64_t(columns)));
    std::printf("arrow rows_as: 64 fields, 2000 rows of 64 columns %.0f, 8000 rows %.0f, 2000 rows of 1024 columns %.0f instructions\n", one, four, columns);
    EXPECT_LE(four, 5.0 * one) << "2000 rows " << one << ", 8000 rows " << four << " instructions";
    EXPECT_LE(columns, 1.5 * one + 200000) << "64 fields from 64 columns " << one << ", from 1024 columns " << columns << " instructions";
}

// The bulk views (coordinator's decision on review c1-g14 M6): texts() and
// binaries() give every value of a utf8/large_utf8 (binary/large_binary)
// column as text(i) (bytes(i)) gives it, read inline, and as a range
// (re-review R3: begin/end, empty: range-for and std::ranges, a random
// access iterator whose value is a slice); another type refused
// (std::invalid_argument), a dictionary-encoded column's values through
// dictionary().texts(); a column of no rows empty
TEST(OfficeArrow, TextsAndBinariesAtOnce) {
    static_assert(std::ranges::random_access_range<office::arrow_texts>);
    static_assert(std::ranges::random_access_range<office::arrow_binaries>);
    static_assert(std::ranges::sized_range<office::arrow_texts>);
    static_assert(std::is_same_v<std::ranges::range_value_t<office::arrow_texts>, sgcl::string_view>);
    static_assert(std::is_same_v<std::ranges::range_value_t<office::arrow_binaries>, sgcl::span<const std::byte>>);
    SKIP_WITHOUT_PYTHON();
    sgcl_test::TempDir dir("office-arrow");
    auto path = (dir.path() / "all.arrow").string();
    ASSERT_EQ(py("arrow_oracle.py", "write " + q(path) + " file none 3").code, 0);
    auto r = office::arrow_reader::open(sgcl::string(path));
    ASSERT_TRUE(r) << r.error().message();
    int seen = 0, dictionaries = 0;
    for (auto& b : r->batches()) {
        ASSERT_TRUE(b) << b.error().message();
        for (size_t c = 0; c < b->column_count(); ++c) {
            auto taken = b->column(c);
            ASSERT_TRUE(taken) << taken.error().message();
            auto& col = *taken;
            auto t = col.field().type;
            bool dict = col.field().dictionary;
            if (!dict && (t == office::arrow_type::utf8 || t == office::arrow_type::large_utf8)) {
                auto all = col.texts();
                ASSERT_TRUE(all) << all.error().message();
                ASSERT_EQ(all->size(), col.size());
                EXPECT_EQ(all->empty(), col.size() == 0);
                uint64_t i = 0;
                for (auto v : *all) {   // range-for: the values in order, as [i] and text(i)
                    auto one = col.text(i);
                    EXPECT_EQ(std::string_view(v.data(), v.size()), std::string_view(one.data(), one.size()));
                    EXPECT_EQ(std::string_view((*all)[i].data(), (*all)[i].size()), std::string_view(one.data(), one.size()));
                    ++i;
                }
                EXPECT_EQ(i, col.size());
                EXPECT_EQ(std::ranges::distance(*all), ptrdiff_t(col.size()));
                if (col.size() >= 3) {
                    auto it = all->begin() + 2;
                    EXPECT_EQ(it - all->begin(), 2);
                    EXPECT_EQ(std::string_view(it[-1].data(), it[-1].size()), std::string_view((*all)[1].data(), (*all)[1].size()));
                    EXPECT_TRUE(all->begin() < it && it < all->end());
                }
                EXPECT_THROW((void)col.binaries(), std::invalid_argument);
                ++seen;
            } else if (!dict && (t == office::arrow_type::binary || t == office::arrow_type::large_binary)) {
                auto all = col.binaries();
                ASSERT_TRUE(all) << all.error().message();
                ASSERT_EQ(all->size(), col.size());
                uint64_t i = 0;
                for (auto v : *all) {
                    auto one = col.bytes(i++);
                    ASSERT_EQ(v.size(), one.size());
                    EXPECT_TRUE(one.empty() || std::memcmp(v.data(), one.data(), one.size()) == 0);
                }
                EXPECT_EQ(i, col.size());
                EXPECT_THROW((void)col.texts(), std::invalid_argument);
                ++seen;
            } else {
                EXPECT_THROW((void)col.texts(), std::invalid_argument);
                EXPECT_THROW((void)col.binaries(), std::invalid_argument);
                if (dict && t == office::arrow_type::utf8) {
                    // the dictionary's values, as the header points to
                    auto values = col.dictionary().texts();
                    ASSERT_TRUE(values) << values.error().message();
                    EXPECT_EQ(values->size(), col.dictionary().size());
                    ++dictionaries;
                }
            }
        }
    }
    EXPECT_GE(seen, 4);   // utf8, large_utf8, binary, large_binary
    EXPECT_GE(dictionaries, 1);
    struct named {
        sgcl::string name;
        void describe(sgcl::field_list& f) {
            f.add("name", name);
        }
    };
    sgcl::vector<named> none;
    auto empty = office::record_batch::of(none);
    ASSERT_TRUE(empty);
    auto nothing = empty->column(0)->texts();
    ASSERT_TRUE(nothing);
    EXPECT_EQ(nothing->size(), 0u);
    EXPECT_TRUE(nothing->empty());
    EXPECT_TRUE(nothing->begin() == nothing->end());
}

// Zero-width values (re-review 2 F1): pyarrow writes binary(0) (every value
// the empty byte string), fixed-size lists of 0 items, lists of binary(0)
// and a dictionary of binary(0), as deltas too. Each is read to pyarrow's
// cells, bytes(i) is empty, and what we write again pyarrow reads to the
// same cells; a typed batch of std::array<..., 0> fields both ways. Before
// the fix bytes(i)/to_json(i) of binary(0) threw std::invalid_argument and
// a delta of a binary(0) dictionary was refused as unsupported.
TEST(OfficeArrow, ZeroWidthValuesAreEmpty) {
    SKIP_WITHOUT_PYTHON();
    sgcl_test::TempDir dir("office-arrow");
    for (const char* format : {"file", "stream"}) {
        for (const char* codec : {"none", "zstd"}) {
            auto path = (dir.path() / (std::string("zero-") + format + "-" + codec + ".arrow")).string();
            auto made = py("arrow_oracle.py", "zerowidth " + q(path) + " " + format + " " + codec);
            ASSERT_EQ(made.code, 0) << made.out;
            auto expect = py("arrow_oracle.py", "dump " + q(path));
            ASSERT_EQ(expect.code, 0) << expect.out.substr(0, 2000);
            auto r = office::arrow_reader::open(sgcl::string(path));
            ASSERT_TRUE(r) << r.error().message();
            EXPECT_EQ(first_difference(sorted_lines(dump(*r)), sorted_lines(normalized(expect.out))), "") << format << " " << codec;
            ASSERT_EQ(r->schema().size(), 5u);
            EXPECT_EQ(r->schema()[0].type, office::arrow_type::fixed_size_binary);
            EXPECT_EQ(r->schema()[0].byte_width, 0);
            EXPECT_EQ(r->schema()[1].type, office::arrow_type::fixed_size_list);
            EXPECT_EQ(r->schema()[1].list_size, 0);
            for (auto& b : r->batches()) {
                ASSERT_TRUE(b) << b.error().message();
                auto fsb = b->column(0);
                ASSERT_TRUE(fsb) << fsb.error().message();
                auto fsl = b->column(1);
                ASSERT_TRUE(fsl) << fsl.error().message();
                auto dict = b->column(4);
                ASSERT_TRUE(dict) << dict.error().message();
                for (uint64_t i = 0; i < b->rows(); ++i) {
                    EXPECT_TRUE(fsb->bytes(i).empty());
                    auto j = fsb->to_json(i);
                    ASSERT_TRUE(j) << j.error().message();
                    EXPECT_EQ(std::string(j->to_string().as_string_view()), fsb->is_null(i) ? "null" : "\"\"");
                    auto [a, e] = fsl->range(i);
                    EXPECT_EQ(a, e);
                }
                auto values = dict->dictionary();
                for (uint64_t i = 0; i < values.size(); ++i) {
                    EXPECT_TRUE(values.bytes(i).empty());
                }
                EXPECT_THROW((void)fsb->bytes(b->rows()), std::out_of_range);
            }
            // written again, every form, and read by pyarrow and by us to the same cells
            for (bool file : {true, false}) {
                for (auto c : {office::arrow_compression::none, office::arrow_compression::lz4_frame, office::arrow_compression::zstd}) {
                    auto ours = (dir.path() / ("zero-ours-" + std::to_string(file) + std::to_string(int(c)) + ".arrow")).string();
                    auto src = office::arrow_reader::open(sgcl::string(path));   // a stream's batches are read once: a reader each
                    ASSERT_TRUE(src) << src.error().message();
                    auto w = office::arrow_writer::create(sgcl::string(ours), src->schema(), {.file = file, .compression = c});
                    ASSERT_TRUE(w) << w.error().message();
                    for (auto& b : src->batches()) {
                        ASSERT_TRUE(b);
                        auto ok = w->write(*b);
                        ASSERT_TRUE(ok) << ok.error().message();
                    }
                    ASSERT_TRUE(w->close());
                    auto got = py("arrow_oracle.py", "dump " + q(ours));
                    ASSERT_EQ(got.code, 0) << got.out.substr(0, 3000);
                    EXPECT_EQ(first_difference(sorted_lines(got.out), sorted_lines(expect.out)), "") << file << " " << int(c);
                    auto again = office::arrow_reader::open(sgcl::string(ours));
                    ASSERT_TRUE(again) << again.error().message();
                    EXPECT_EQ(first_difference(sorted_lines(dump(*again)), sorted_lines(normalized(expect.out))), "");
                }
            }
        }
    }
    // a dictionary of binary(0) grown by deltas
    auto deltas = (dir.path() / "zero-deltas.arrows").string();
    ASSERT_EQ(py("arrow_oracle.py", "zerodeltas " + q(deltas)).code, 0);
    auto expect = py("arrow_oracle.py", "dump " + q(deltas));
    ASSERT_EQ(expect.code, 0) << expect.out;
    auto r = office::arrow_reader::open(sgcl::string(deltas));
    ASSERT_TRUE(r) << r.error().message();
    EXPECT_EQ(first_difference(sorted_lines(dump(*r)), sorted_lines(normalized(expect.out))), "");
}

namespace {
    struct zero_wide {
        int32_t id = 0;
        std::array<std::byte, 0> none{};
        std::array<int32_t, 0> nothing{};
        std::array<int32_t, 2> two{};   // an array of numbers at all (its shape called a null read_elements: a crash)
        void describe(sgcl::field_list& f) {
            f.add("id", id);
            f.add("none", none);
            f.add("nothing", nothing);
            f.add("two", two);
        }
    };

    struct zero_lists {
        std::array<sgcl::vector<int32_t>, 0> lists{};
        void describe(sgcl::field_list& f) {
            f.add("lists", lists);
        }
    };
}

TEST(OfficeArrow, ZeroWidthTypedFields) {
    sgcl::vector<zero_wide> data;
    for (int i = 0; i < 3; ++i) data.push_back({i, {}, {}, {i, -i}});
    auto b = office::record_batch::of(data);
    ASSERT_TRUE(b) << b.error().message();
    ASSERT_EQ(b->column_count(), 4u);
    EXPECT_EQ(b->schema()[1].type, office::arrow_type::fixed_size_binary);
    EXPECT_EQ(b->schema()[1].byte_width, 0);
    EXPECT_EQ(b->schema()[2].type, office::arrow_type::fixed_size_list);
    EXPECT_EQ(b->schema()[2].list_size, 0);
    EXPECT_EQ(std::string(b->column(1)->to_json(2)->to_string().as_string_view()), "\"\"");
    EXPECT_EQ(std::string(b->column(2)->to_json(2)->to_string().as_string_view()), "[]");
    int n = 0;
    for (auto& r : b->rows_as<zero_wide>()) {
        ASSERT_TRUE(r) << r.error().message();
        EXPECT_EQ(r->id, n);
        EXPECT_EQ(r->two[0], n);
        EXPECT_EQ(r->two[1], -n);
        ++n;
    }
    EXPECT_EQ(n, 3);
    // an array of no lists: no element to read the list's shape from, refused
    sgcl::vector<zero_lists> lists(2);
    auto refused = office::record_batch::of(lists);
    ASSERT_FALSE(refused);
    EXPECT_NE(std::string(refused.error().message().as_string_view()).find("an array of no elements"), std::string::npos) << refused.error().message();
    SKIP_WITHOUT_PYTHON();
    sgcl_test::TempDir dir("office-arrow");
    auto path = (dir.path() / "zero-typed.arrow").string();
    auto w = office::arrow_writer::create(sgcl::string(path), b->schema());
    ASSERT_TRUE(w);
    ASSERT_TRUE(w->write(*b));
    ASSERT_TRUE(w->close());
    auto schema = py("arrow_oracle.py", "schema " + q(path));
    ASSERT_EQ(schema.code, 0) << schema.out;
    EXPECT_EQ(schema.out, "id\tint32\tFalse\nnone\tfixed_size_binary[0]\tFalse\nnothing\tfixed_size_list<item: int32 not null>[0]\tFalse\n"
                          "two\tfixed_size_list<item: int32 not null>[2]\tFalse\n");
    auto cells = py("arrow_oracle.py", "dump " + q(path));
    ASSERT_EQ(cells.code, 0) << cells.out;
    EXPECT_EQ(sorted_lines(cells.out), sorted_lines("0 0 0\t0\n0 1 0\t1\n0 2 0\t2\n0 0 1\t\"\"\n0 1 1\t\"\"\n0 2 1\t\"\"\n0 0 2\t[]\n0 1 2\t[]\n0 2 2\t[]\n"
                                                    "0 0 3\t[0,0]\n0 1 3\t[1,-1]\n0 2 3\t[2,-2]\n"));
}

// A union's type ids as the schema gives them (package 1313: a row's id
// finds its branch in a map made once a schema, where it was a scan of the
// ids a row). pyarrow writes each stream and its ids are then changed in
// place (arrow_oracle.py unionids); pyarrow's full validation is the oracle:
// where it takes the stream, every cell reads as its dump reads it (ids
// 5 7; a dense union; no ids in the schema, read as 0, 1; an id given twice,
// its last place's branch, as pyarrow reads it too); where it refuses, so
// does the reader (an id past int8 whose low byte is a row's, an id of no
// branch), but for two deliberate differences, read here as the format's
// ids and children say and named on arrow_field's page:
//   - more ids than children (pyarrow: "Union should get the same number of
//     fields as type codes"): the ids past the children name none, so the
//     third id, 5 again, leaves 5 the first branch's. Before, to_json took
//     the last id of all (the third, past the two children) and failed with
//     "to_json: a union's type id of no branch" where the column's check had
//     taken the row;
//   - a negative id (pyarrow: "Union type code out of bounds"): an int8 id
//     the schema names, read as its branch.
// Each case is read at 4 rows and at 40 (its rows and values given ten
// times), and with 10 null branches after its own (ids 100, 101, ...; for
// noids 2, 3, ...) which no row names: a union of 8 branches at most has no
// map, a row's id found by a scan of its ids (UnionScanBranches); a wider
// one's check finds the branch of a few rows by a binary search of its ids
// and of more by a table (UnionTableRows). Padded, extra's cut of one child
// takes the last padding branch, so its third id, 5, names the int8 branch
// and a row of 5 reads its 0
TEST(OfficeArrow, AUnionsIdsReadAsTheSchemaGivesThem) {
    SKIP_WITHOUT_PYTHON();
    static_assert(4 <= office::detail::UnionTableRows && 40 > office::detail::UnionTableRows);
    static_assert(3 <= office::detail::UnionScanBranches && 12 > office::detail::UnionScanBranches);
    sgcl_test::TempDir dir("office-arrow-unions");
    // the rows 5 7 7 5 given `times` times, read alone: the first branch's
    // value of each row (10, 11, 12, 13 again and again), or the int8
    // branch's 0 (`int8`), or the second's ("a" to "d")
    auto read_alone = [](int times, bool int8) {
        std::string out;
        for (int r = 0; r < 4 * times; ++r) {
            const int k = r % 4;
            const std::string first = int8 ? "0" : std::to_string(10 + k);
            out += "0 " + std::to_string(r) + " 0\t" + (k == 0 || k == 3 ? first : std::string("\"") + "abcd"[k] + "\"") + "\n";
        }
        return out;
    };
    ASSERT_EQ(read_alone(1, false), "0 0 0\t10\n0 1 0\t\"b\"\n0 2 0\t\"c\"\n0 3 0\t13\n");
    for (int pad : {0, 10})
    for (int times : {1, 10})
    for (const char* c : {"codes", "dense", "noids", "dup", "extra", "negative", "wide", "noid"}) {
        const std::string name = std::string(c) + " x" + std::to_string(times) + " pad " + std::to_string(pad);
        const auto path = (dir.path() / (std::string(c) + std::to_string(times) + "p" + std::to_string(pad) + ".arrows")).string();
        auto w = py("arrow_oracle.py", "unionids " + q(path) + " " + c + " " + std::to_string(times) + " " + std::to_string(pad));
        ASSERT_EQ(w.code, 0) << name << ": " << w.out;
        auto check = py("arrow_oracle.py", "check " + q(path));
        ASSERT_EQ(check.code, 0) << name << ": " << check.out;
        const bool valid = check.out.rfind("valid", 0) == 0;
        const auto data = file_bytes(path);
        auto r = office::arrow_reader::from_bytes(data);
        ASSERT_TRUE(r) << name << ": " << r.error().message();
        const std::string ours = dump(*r);
        if (valid) {
            auto expect = py("arrow_oracle.py", "dump " + q(path));
            ASSERT_EQ(expect.code, 0) << name << ": " << expect.out;
            EXPECT_EQ(first_difference(sorted_lines(ours), sorted_lines(normalized(expect.out))), "") << name;
        } else if (std::string(c) == "extra" || std::string(c) == "negative") {
            EXPECT_EQ(ours, read_alone(times, std::string(c) == "extra" && pad > 0)) << name << " (pyarrow: " << check.out << ")";
        } else {
            EXPECT_EQ(ours, "error: batch: a union's type id of no branch") << name << " (pyarrow: " << check.out << ")";
        }
    }
}

// The work of a union column's rows is the rows', whatever the number of
// branches (package 1313, the peer stores' K1): a union of n branches and
// 2000 n rows, the ids 0, 1, ... (an id its branch) and 1, 3, 5, ... (a
// table made once a check from the schema's pairs), the column taken (its
// check); and every row of the first made JSON (the schema's map, at once).
// Before, each row's id was looked up by a scan of the ids, in the check and
// in to_json: rows x branches. On the code before, the checks measured 14.5
// (n = 16 against 64) and 14.1 (12 against 48) times, to_json 6.7 (31
// against 124: its own work a row hides the scan's at smaller sizes, 5.6 at
// 16 against 64); now 3.8, 3.8 and 4.0. Every n is past UnionScanBranches
// (a union of 8 branches at most scans its 8 ids a row, a bounded work)
TEST(OfficeArrow, AUnionRowsBranchIsFoundAtOnce) {
    SKIP_WITHOUT_PYTHON();
    auto made_of = [](std::string kind) {
        return [kind](size_t n) {
            return oracle_file("unions " + std::to_string(n) + " " + std::to_string(2000 * n) + kind,
                               "unions" + std::to_string(n) + (kind.empty() ? "" : "odd") + ".arrows");
        };
    };
    auto checked = [](const std::string& data) {
        auto r = office::arrow_reader::from_bytes(bytes(data));
        size_t n = 0;
        for (auto& b : r->batches()) {
            auto c = b->column(0);
            n += c ? c->size() : 0;
        }
        return n;
    };
    auto as_json = [](const std::string& data) {
        auto r = office::arrow_reader::from_bytes(bytes(data));
        size_t n = 0;
        for (auto& b : r->batches()) {
            auto c = b->column(0);
            for (uint64_t i = 0; c && i < c->size(); ++i) {
                n += c->to_json(i) ? 1 : 0;
            }
        }
        return n;
    };
    for (const char* kind : {"", " odd"}) {
        auto made = made_of(kind);
        ASSERT_EQ(checked(made(8)), 16000u) << kind;
        // 63 branches at most of odd ids (int8), 127 of the others; n above
        // UnionScanBranches, both sizes of a map
        EXPECT_LINEAR(made, checked, linearity::Options{.n = size_t(*kind ? 12 : 16), .max_n = size_t(*kind ? 60 : 124)});
    }
    auto made = made_of("");
    ASSERT_EQ(as_json(made(8)), 16000u);
    EXPECT_LINEAR(made, as_json, linearity::Options{.n = 31, .max_n = 124});
}

// A batch of many small compressed buffers allocates no decompressor state
// for each (package 1313, the peer stores' K2): a column of 4 nulls is two
// buffers of tens of bytes, and Zstandard's work (153 676 B, a 160 KiB block
// from malloc) was made for each, 327 680 B of operator new a column on top
// of the column's own; now it is the thread's lent scratch, taken again by
// every buffer. LZ4's frames never took one. The plain bytes a column
// allocates, n = 200 columns read after a read of the same file
TEST(OfficeArrowMemory, SmallCompressedBuffersTakeNoDecompressorEach) {
    SKIP_WITHOUT_PYTHON();
    if (!memory_meter::unmanaged_counted()) {
        GTEST_SKIP() << "the unmanaged memory is not counted in this program";
    }
    for (const char* codec : {"zstd", "lz4"}) {
        auto data = oracle_file(std::string("nulls 200 4 ") + codec, std::string("smallbuffers-") + codec + ".arrow");
        ASSERT_EQ(read_every_batch(data), 4u) << codec;   // warm: the thread's scratch made
        memory_meter m;
        const size_t rows = read_every_batch(data);
        m.stop();
        EXPECT_EQ(rows, 4u);
        const double per_column = double(m.unmanaged().allocated_bytes) / 200;
        std::printf("arrow, 200 columns of %s buffers: unmanaged allocated %zu, %.1f a column\n", codec,
                    size_t(m.unmanaged().allocated_bytes), per_column);
        EXPECT_LT(per_column, 1024.0) << codec;
    }
}

// A batch read keeps its nodes, their children and its roots in managed
// memory, and a file's reader its batches' blocks (DESIGN 886): the plain
// memory a batch of 5 columns keeps, held, is its byte a column of checks
TEST(OfficeArrowMemory, ABatchKeepsItsNodesInManagedMemory) {
    auto b = office::record_batch::of(rows(50));
    ASSERT_TRUE(b);
    sgcl::io::buffer out;
    auto w = office::arrow_writer::create(out, b->schema());
    ASSERT_TRUE(w);
    ASSERT_TRUE(w->write(*b));
    ASSERT_TRUE(w->close());
    const auto file = out.data();
    EXPECT_LT(plain_bytes_per_object("arrow batch of 5 columns", 200, [&](size_t) {
        return office::arrow_reader::from_bytes(file).value().batch(0).value();
    }), 128.0);
}

