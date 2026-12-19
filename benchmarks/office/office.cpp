//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The office module: spreadsheets (XLSX, ODS), Avro object container files,
// Arrow IPC files, each written and read in memory. Go has none of them in
// its standard library; the references are Python's (benchmarks/python/
// office.py: openpyxl, fastavro, pyarrow from ~/Programming/oracles/venv-g14)
// on the files `dump` writes.
//   office sgcl <op> [n=100000] [seconds=2] [entries=4]
//
//   xlsx_write  n rows of ten cells (five numbers, three strings, a boolean,
//               an integer) written as XLSX into memory
//   xlsx_read   those rows read back, every cell visited
//   ods_write   ods_read   the same as ODS (no reference on the machine)
//   avro_write  n records (id, name, score, flag) of a type written as an
//               Avro container, deflate (avro_null_write: no codec)
//   avro_read   avro_null_read   those records read back as the type
//   avro_resolved_read  the deflate file read through a reader's schema (the
//               fields in the reverse order, one more with its default)
//   arrow_write n rows of the type made a record batch and written as an
//               Arrow IPC file
//   arrow_of    n rows of the type made a record batch (record_batch::of)
//   arrow_of_nested  the same of a record with a list of four numbers, a
//               hashed map of four entries (put in the order of its keys)
//               and a record by value
//   arrow_of_map_records [n] [seconds] [entries=4]  the same of a record
//               with a hashed map of `entries` records of two numbers (they
//               run none of the program's code: core's key order by places)
//   arrow_of_sorted_map_records [n] [seconds] [entries=4]  the same of a
//               sorted map of records (already in the order of their keys)
//   arrow_of_list_records [n] [seconds] [entries=4]  the same of a record
//               with a list (sgcl::list) of `entries` records (the list's
//               own iteration)
//   arrow_of_map_labels  arrow_of_sorted_map_labels  arrow_of_list_labels
//               [n] [seconds] [entries=4]  the same of records of a number
//               and a text type (its to_text the program's code): each
//               element's node held (package 1559)
//   arrow_of_list_numbers [n] [seconds] [entries=4]  the same of a list of
//               numbers (the control: plain values, the list's own
//               iteration)
//   arrow_read  the file read, its columns summed (the names' lengths too,
//               through arrow_column::texts(): every value read inline)
//   arrow_read_calls  the same, the names' lengths through text(i), a call each
//   arrow_numbers  the same, the numeric columns alone
//   arrow_zstd  arrow_read of the file written with Zstandard bodies
//   arrow_rows_as  the file's rows read as the type (record_batch::rows_as),
//               each summed
//   arrow_rows_as_described  the same of a type whose records nest two
//               levels deep, each with a virtual function (described object
//               by object: a field list made for each record of each row)
//   xlsx_write_rows  n records (id, name, an optional score: every third
//               none, an optional flag) of a type written as XLSX rows
//               (sheet_writer::write_rows): a cell from each entry
//   xlsx_rows_as  those rows read back as the type (sheet::rows_as): each
//               entry set from its cell, an optional's value made
//   xlsx_encrypted_read  the XLSX rows written with a password (agile,
//               spinCount 100 000) opened with it and read: the key's hash
//               chain, the package decrypted, the rows
//   ods_whole_read  ods_entries_read  the same as ODS, the whole package
//               (Argon2id 64 MiB) or each entry (PBKDF2 100 000) encrypted
//   agile_decrypt  agile_encrypt  decrypt_package / encrypt_package of the
//               XLSX package with spinCount 1: the AES and HMAC passes
//   odf_decrypt decrypt_package of the ODS package, each entry encrypted
//               (PBKDF2 of 1 round): the entries decrypted, inflated, checked
//   xlsx_read_all  ods_read_all  the rows of xlsx_read / ods_read read whole
//               by sheet::read_all (n = 10000: 100 000 cells), every cell
//               visited
//   arrow_to_json  n rows of a list of eight records (an integer, a text, a
//               number) written as an Arrow IPC file (n = 5000: about 1 MiB),
//               every row of the column made JSON by arrow_column::to_json
//   arrow_to_json_text  n rows of a record (an integer, a text of 100 to 163
//               characters) as an Arrow IPC file (n = 5000: about 0.7 MiB),
//               every value of the text column made JSON by to_json (a dense
//               text column: every byte of the text is charged to the bound)
//   cfb_write  cfb_read  a compound file of n streams of 100 bytes written,
//               read (entries listed, every stream read)
//   avro_letgo  n Avro writers (no codec) each given 1000 records (about 28
//               KB, under a block: none written) and let go of unclosed
//   xlsx_letgo  n XLSX writers each given a sheet of 160 rows of ten numbers
//               (about 48 KB, under the 64 KiB a sheet writes out at) and let
//               go of unclosed; both: what the dropped writers gathered waits
//               for their sweep (DESIGN 1419), no reference; ns/row is a
//               writer's, and with SGCL_BENCH_GC=1 a line of the collector's
//               cycles follows
//   decrypt_file <in> <out> <password>  encrypt_file <in> <out> <password>
//               one decrypt_package / encrypt_package (spinCount 100 000) of
//               a file: msoffcrypto-tool's -p and -e, timed as programs
//   arrow_file <file> [seconds]  arrow_file_json <file> [seconds]  an Arrow
//               file or stream read whole in memory, every batch, every column
//               taken (its values checked); _json: every row of every column
//               made JSON by to_json. The files of the Arrow oracle
//               (tests/office/oracle/arrow_oracle.py, run from the venv):
//               `unions <f> 64 128000` (a union column of 64 branches),
//               `unions <f> 63 128000 odd` (ids 1, 3, 5, ...: a table made
//               once a column check), `nulls <f> 1000 4 zstd` (1000 columns of
//               two Zstandard buffers of tens of bytes each), `batches <f>
//               1000 zstd` (1000 batches of one such column), `smallunions
//               <f> 4000 odd` and `... id` (4000 union columns of 2 branches
//               and 4 rows, ids 3 1 and 0 1), `smallunions <f> 4000 odd
//               struct` (one struct of 4000 such unions, 1 row); no reference
//               (pyarrow's reading is the tests' oracle, not a benchmark)
//   arrow_ownbytes [bytes=16] [rows=10000] [rounds=5]  record_batch::rows_as
//               of rows (id, in: a struct of a, blob, blob `bytes` bytes) into
//               four types: `in` a record by value (root) or an optional's
//               value (opt), blob a library vector<byte> (lib) or a contiguous
//               byte type of the program's own with resize (own); cases
//               round-robin in one loop, nanoseconds per row printed as
//               lib_ns, own_ns, libopt_ns, ownopt_ns (DESIGN 1515, round 4:
//               a program's own byte type with no optional above it set at
//               once, below one a byte at a time); no reference
//   arrow_ownwrite [bytes=16] [rows=10000] [rounds=5]  record_batch::of
//               of rows (id, in: a struct of a, blob) with blob a library
//               vector<byte> (lib) or a contiguous byte type of the program's
//               own (own), of rows (id, blob) with blob an optional's own
//               value of either (libopt, ownopt), and of rows (id, in: a
//               struct of a, c) (plain, no bytes: the control); cases
//               round-robin in one loop, nanoseconds per row printed as
//               lib_ns, own_ns, libopt_ns, ownopt_ns, plain_ns (DESIGN 1515,
//               round 5: a program's own byte type's count and data the
//               program's code, the places found again after each); no
//               reference
//   dump <dir>  book.xlsx, data.avro, data_null.avro, data.arrow of n rows;
//               book-encrypted.xlsx (password "bench"); nested.arrow
//               (arrow_to_json's file); text.arrow (arrow_to_json_text's)
//
// Prints nanoseconds per operation and per row.
#include <benchmarks/common.h>
#include <benchmarks/gc_line.h>
#include <sgcl/core/list.h>
#include <sgcl/core/map.h>
#include <sgcl/core/sorted_map.h>
#include <sgcl/io.h>
#include <sgcl/office.h>
#include <sgcl/encoding/compound_file.h>

#include <cstdlib>
#include <cstring>
#include <fstream>
#include <string>
#include <type_traits>
#include <vector>

using namespace sgcl;

namespace {
    volatile double sink = 0;

    struct rec {
        int64_t id = 0;
        string name;
        double score = 0;
        bool flag = false;

        void describe(field_list& f) {
            f.add("id", id);
            f.add("name", name);
            f.add("score", score);
            f.add("flag", flag);
        }
    };

    // A record with optionals: the cells of xlsx_write_rows and xlsx_rows_as
    struct opt_rec {
        int64_t id = 0;
        string name;
        optional<double> score;
        optional<bool> flag;

        void describe(field_list& f) {
            f.add("id", id);
            f.add("name", name);
            f.add("score", score);
            f.add("flag", flag);
        }
    };

    // Records with virtual functions, described object by object (no table
    // made once): arrow_rows_as_described, two nested levels a row
    struct described_leaf {
        int64_t v = 0;

        virtual ~described_leaf() = default;

        void describe(field_list& f) {
            f.add("v", v);
        }
    };

    struct described_inner {
        double score = 0;
        bool flag = false;
        described_leaf leaf;

        virtual ~described_inner() = default;

        void describe(field_list& f) {
            f.add("score", score);
            f.add("flag", flag);
            f.add("leaf", leaf);
        }
    };

    struct described_rec {
        int64_t id = 0;
        string name;
        described_inner inner;

        virtual ~described_rec() = default;

        void describe(field_list& f) {
            f.add("id", id);
            f.add("name", name);
            f.add("inner", inner);
        }
    };

    vector<opt_rec> opt_records(size_t n) {
        vector<opt_rec> v;
        v.reserve(n);
        for (size_t i = 0; i < n; ++i) {
            opt_rec r;
            r.id = int64_t(i) * 7919;
            r.name = string("name-" + std::to_string(i));
            if (i % 3 != 0) r.score = double(i) * 0.5;
            r.flag = i % 2 == 0;
            v.push_back(std::move(r));
        }
        return v;
    }

    const char* const AvroSchema = R"({"type":"record","name":"rec","fields":[{"name":"id","type":"long"},{"name":"name","type":"string"},)"
                                   R"({"name":"score","type":"double"},{"name":"flag","type":"boolean"}]})";

    vector<rec> records(size_t n) {
        vector<rec> v;
        v.reserve(n);
        for (size_t i = 0; i < n; ++i) {
            rec r;
            r.id = int64_t(i) * 7919;
            r.name = string("name-" + std::to_string(i));
            r.score = double(i) * 0.5;
            r.flag = i % 2 == 0;
            v.push_back(std::move(r));
        }
        return v;
    }

    // A record with a list, a hashed map and a record by value: arrow_of_nested
    struct point_rec {
        double x = 0;
        double y = 0;

        void describe(field_list& f) {
            f.add("x", x);
            f.add("y", y);
        }
    };

    struct nested_rec {
        int64_t id = 0;
        vector<int64_t> values;
        map<string, int64_t> counts;
        point_rec at;

        void describe(field_list& f) {
            f.add("id", id);
            f.add("values", values);
            f.add("counts", counts);
            f.add("at", at);
        }
    };

    // Four values and four entries a record (keys "c0" to "c3", hashed, of numbers: written in key order by core's sorted iteration)
    vector<nested_rec> nested_records(size_t n) {
        vector<nested_rec> v;
        v.reserve(n);
        for (size_t i = 0; i < n; ++i) {
            nested_rec r;
            r.id = int64_t(i);
            for (int k = 0; k < 4; ++k) {
                r.values.push_back(int64_t(i) * 4 + k);
                r.counts.insert_or_assign(string("c" + std::to_string(k)), int64_t(i) + k);
            }
            r.at = {double(i), double(i) * 0.5};
            v.push_back(std::move(r));
        }
        return v;
    }

    // A hashed map of four records a row: arrow_of_map_records
    struct map_rec {
        int64_t id = 0;
        map<string, point_rec> points;

        void describe(field_list& f) {
            f.add("id", id);
            f.add("points", points);
        }
    };

    // A text type (its to_text the program's code) in a record: the _labels
    // cases, whose containers' elements the walk holds
    struct label {
        int64_t n = 0;

        string to_text() const {
            return string(std::to_string(n));
        }

        static optional<label> from_text(const string& s) {
            return label{std::atoll(std::string(s.as_string_view()).c_str())};
        }
    };

    struct label_rec {
        double x = 0;
        label l;

        void describe(field_list& f) {
            f.add("x", x);
            f.add("l", l);
        }
    };

    template<class V>
    V point_value(size_t i, size_t k) {
        if constexpr (std::is_same_v<V, label_rec>) {
            return label_rec{double(i), label{int64_t(k)}};
        } else {
            return V{double(i), double(k)};
        }
    }

    template<class V>
    struct hmap_of {
        int64_t id = 0;
        map<string, V> points;

        void describe(field_list& f) {
            f.add("id", id);
            f.add("points", points);
        }
    };

    template<class V>
    struct smap_of {
        int64_t id = 0;
        sorted_map<string, V> points;

        void describe(field_list& f) {
            f.add("id", id);
            f.add("points", points);
        }
    };

    template<class V>
    struct list_of {
        int64_t id = 0;
        list<V> points;

        void describe(field_list& f) {
            f.add("id", id);
            f.add("points", points);
        }
    };

    // A sorted map, a list of records, a list of numbers: the cases after it
    struct sorted_map_rec {
        int64_t id = 0;
        sorted_map<string, point_rec> points;

        void describe(field_list& f) {
            f.add("id", id);
            f.add("points", points);
        }
    };

    struct list_rec {
        int64_t id = 0;
        list<point_rec> points;

        void describe(field_list& f) {
            f.add("id", id);
            f.add("points", points);
        }
    };

    struct list_num {
        int64_t id = 0;
        list<int64_t> values;

        void describe(field_list& f) {
            f.add("id", id);
            f.add("values", values);
        }
    };

    // Rows of `entries` records under the keys p0, p1, ...
    template<class R, class V = point_rec>
    vector<R> map_records(size_t n, size_t entries) {
        vector<R> v;
        v.reserve(n);
        for (size_t i = 0; i < n; ++i) {
            R r;
            r.id = int64_t(i);
            for (size_t k = 0; k < entries; ++k) {
                r.points.insert_or_assign(string("p" + std::to_string(k)), point_value<V>(i, k));
            }
            v.push_back(std::move(r));
        }
        return v;
    }

    template<class R, class V = point_rec>
    vector<R> list_records(size_t n, size_t entries) {
        vector<R> v;
        v.reserve(n);
        for (size_t i = 0; i < n; ++i) {
            R r;
            r.id = int64_t(i);
            for (size_t k = 0; k < entries; ++k) {
                r.points.push_back(point_value<V>(i, k));
            }
            v.push_back(std::move(r));
        }
        return v;
    }

    vector<list_num> list_numbers(size_t n, size_t entries) {
        vector<list_num> v;
        v.reserve(n);
        for (size_t i = 0; i < n; ++i) {
            list_num r;
            r.id = int64_t(i);
            for (size_t k = 0; k < entries; ++k) {
                r.values.push_back(int64_t(i * entries + k));
            }
            v.push_back(std::move(r));
        }
        return v;
    }

    std::string bytes_of(const io::buffer& b) {
        auto d = b.data();
        return std::string(reinterpret_cast<const char*>(d.data()), d.size());
    }

    span<const std::byte> view(const std::string& s) {
        return span<const std::byte>(reinterpret_cast<const std::byte*>(s.data()), s.size());
    }

    // the bytes of a string with the string as their owner: what a reader
    // that keeps its input takes, shared, no copy
    slice<const std::byte> held(const string& s) {
        return as_bytes(s.as_slice());
    }

    const std::string Password = "bench";

    crypto::secret_text password() {
        return crypto::secret_text(std::string_view(Password));
    }

    std::string sheet_bytes(size_t n, office::workbook_format f, bool encrypted = false, office::odf_encryption odf = office::odf_encryption::per_entry) {
        io::buffer out;
        office::workbook_write_options o{.format = f, .odf = odf};
        if (encrypted) {
            o.password = password();
        }
        auto w = office::workbook_writer::create(io::writer(out), o).value();
        (void)w.add_sheet("S");
        for (size_t r = 0; r < n; ++r) {
            (void)w.write_row({double(r), double(r) * 1.5, double(r) / 3, double(r) + 0.25, double(r) * 2, string("text " + std::to_string(r)), string("x"),
                               string("label"), r % 2 == 0, int64_t(r)});
        }
        (void)w.close();
        return bytes_of(out);
    }

    std::string records_bytes(const vector<opt_rec>& rs) {
        io::buffer out;
        auto w = office::workbook_writer::create(io::writer(out)).value();
        (void)w.add_sheet("S");
        if (!w.write_rows(rs)) std::abort();
        (void)w.close();
        return bytes_of(out);
    }

    size_t records_read(const string& data) {
        auto book = office::workbook::from_bytes(held(data)).value();
        size_t n = 0;
        double sum = 0;
        for (auto& r : book.sheet_at(0)->rows_as<opt_rec>()) {
            if (!r) std::abort();
            sum += double(r->id) + r->score.value_or(0) + (r->flag.value_or(false) ? 1 : 0) + double(r->name.size());
            ++n;
        }
        sink = sink + sum;
        return n;
    }

    size_t sheet_read(const string& data, bool encrypted = false) {
        office::sheet_read_options o;
        if (encrypted) {
            o.password = password();
        }
        auto book = office::workbook::from_bytes(held(data), o).value();
        size_t cells = 0;
        double sum = 0;
        for (auto& row : book.sheet_at(0)->rows()) {
            for (auto& c : *row) {
                ++cells;
                if (c.type() == office::cell::kind::number) sum += c.number();
            }
        }
        sink = sink + sum;
        return cells;
    }

    std::string avro_bytes(const vector<rec>& rs, office::avro_codec codec) {
        io::buffer out;
        office::avro_write_options o;
        o.codec = codec;
        auto w = office::avro_file_writer::create(io::writer(out), encoding::avro_schema(string(AvroSchema)), o).value();
        for (auto& r : rs) (void)w.write(r);
        (void)w.close();
        return bytes_of(out);
    }

    // n writers let go of unclosed with what they gathered (avro_letgo,
    // xlsx_letgo above)
    size_t avro_letgo(const vector<rec>& rs, size_t n) {
        const encoding::avro_schema schema{string(AvroSchema)};
        office::avro_write_options o;
        o.codec = office::avro_codec::null;
        for (size_t i = 0; i < n; ++i) {
            auto w = office::avro_file_writer::create(io::writer(io::discard), schema, o).value();
            for (auto& r : rs) (void)w.write(r);
        }
        return n;
    }

    size_t xlsx_letgo(size_t n) {
        for (size_t i = 0; i < n; ++i) {
            auto w = office::workbook_writer::create(io::writer(io::discard)).value();
            (void)w.add_sheet("S");
            for (size_t r = 0; r < 160; ++r) {
                const double v = double(r + i);
                (void)w.write_row({v, v * 1.5, v / 3, v + 0.25, v * 2, v - 1, v * 3, v + 7, v / 7, v * 0.125});
            }
        }
        return n;
    }

    const char* const AvroReader = R"({"type":"record","name":"rec","fields":[{"name":"flag","type":"boolean"},{"name":"score","type":"double"},)"
                                   R"({"name":"name","type":"string"},{"name":"id","type":"long"},{"name":"extra","type":"string","default":"x"}]})";

    size_t avro_read(const std::string& data, const encoding::avro_schema* reader = nullptr) {
        io::buffer in;
        (void)in.write(view(data));
        auto r = office::avro_file_reader::open(io::reader(in)).value();
        size_t n = 0;
        double sum = 0;
        for (auto& x : reader ? r.read<rec>(*reader) : r.read<rec>()) {
            sum += x->score + double(x->id) + double(x->name.size());
            ++n;
        }
        sink = sink + sum;
        return n;
    }

    std::string arrow_bytes(const vector<rec>& rs, office::arrow_compression c = office::arrow_compression::none) {
        io::buffer out;
        auto batch = office::record_batch::of(rs).value();
        auto w = office::arrow_writer::create(io::writer(out), batch.schema(), {.compression = c}).value();
        (void)w.write(batch);
        (void)w.close();
        return bytes_of(out);
    }

    // texts: 0 none (the numbers alone), 1 the names through texts(), 2 through text(i)
    size_t arrow_read(const string& data, int texts = 1) {
        auto r = office::arrow_reader::from_bytes(held(data)).value();
        size_t rows = 0;
        double sum = 0;
        for (auto& b : r.batches()) {
            auto ids = b->column(0)->int64s();
            auto scores = b->column(2)->float64s();
            // sums of independent lanes, as a vectorized kernel adds (one
            // running double would time its additions' latency, not the read)
            int64_t isum = 0;
            double d[4] = {0, 0, 0, 0};
            size_t i = 0;
            for (; i < ids.size(); ++i) isum += ids[i];
            for (i = 0; i + 4 <= scores.size(); i += 4) {
                d[0] += scores[i];
                d[1] += scores[i + 1];
                d[2] += scores[i + 2];
                d[3] += scores[i + 3];
            }
            for (; i < scores.size(); ++i) d[0] += scores[i];
            sum += double(isum) + d[0] + d[1] + d[2] + d[3];
            if (texts == 1) {
                auto names = b->column(1)->texts().value();
                size_t length = 0;
                for (auto name : names) length += name.size();
                sum += double(length);
            } else if (texts == 2) {
                auto names = b->column(1).value();
                size_t length = 0;
                for (size_t k = 0; k < ids.size(); ++k) length += names.text(k).size();
                sum += double(length);
            }
            rows += b->rows();
        }
        sink = sink + sum;
        return rows;
    }

    size_t arrow_rows_as(const string& data) {
        auto r = office::arrow_reader::from_bytes(held(data)).value();
        size_t rows = 0;
        double sum = 0;
        for (auto& b : r.batches()) {
            for (auto& x : b->rows_as<rec>()) {
                sum += x->score + double(x->id) + double(x->name.size());
                ++rows;
            }
        }
        sink = sink + sum;
        return rows;
    }

    std::string described_bytes(size_t n) {
        vector<described_rec> rs;
        rs.reserve(n);
        for (size_t i = 0; i < n; ++i) {
            described_rec r;
            r.id = int64_t(i) * 7919;
            r.name = string("name-" + std::to_string(i));
            r.inner.score = double(i) * 0.5;
            r.inner.flag = i % 2 == 0;
            r.inner.leaf.v = int64_t(i);
            rs.push_back(std::move(r));
        }
        io::buffer out;
        auto batch = office::record_batch::of(rs).value();
        auto w = office::arrow_writer::create(io::writer(out), batch.schema()).value();
        (void)w.write(batch);
        (void)w.close();
        return bytes_of(out);
    }

    size_t described_rows_as(const string& data) {
        auto r = office::arrow_reader::from_bytes(held(data)).value();
        size_t rows = 0;
        double sum = 0;
        for (auto& b : r.batches()) {
            for (auto& x : b->rows_as<described_rec>()) {
                sum += x->inner.score + double(x->id) + double(x->name.size()) + double(x->inner.leaf.v);
                ++rows;
            }
        }
        sink = sink + sum;
        return rows;
    }

    size_t sheet_read_all(const string& data) {
        auto book = office::workbook::from_bytes(held(data)).value();
        auto rows = book.sheet_at(0)->read_all().value();
        size_t cells = 0;
        double sum = 0;
        for (auto& row : rows) {
            for (auto& c : row) {
                ++cells;
                if (c.type() == office::cell::kind::number) sum += c.number();
            }
        }
        sink = sink + sum;
        return cells;
    }

    struct item {
        int64_t a = 0;
        string b;
        double c = 0;

        void describe(field_list& f) {
            f.add("a", a);
            f.add("b", b);
            f.add("c", c);
        }
    };

    struct nest {
        int64_t id = 0;
        vector<item> items;

        void describe(field_list& f) {
            f.add("id", id);
            f.add("items", items);
        }
    };

    std::string nested_bytes(size_t n) {
        vector<nest> v;
        v.reserve(n);
        for (size_t i = 0; i < n; ++i) {
            nest x;
            x.id = int64_t(i);
            for (int k = 0; k < 8; ++k) {
                item it;
                it.a = int64_t(i * 8 + size_t(k));
                it.b = string("v" + std::to_string(i * 8 + size_t(k)));
                it.c = double(i) / 8 + k;
                x.items.push_back(std::move(it));
            }
            v.push_back(std::move(x));
        }
        io::buffer out;
        auto batch = office::record_batch::of(v).value();
        auto w = office::arrow_writer::create(io::writer(out), batch.schema()).value();
        (void)w.write(batch);
        (void)w.close();
        return bytes_of(out);
    }

    struct line {
        int64_t id = 0;
        string text;

        void describe(field_list& f) {
            f.add("id", id);
            f.add("text", text);
        }
    };

    std::string text_bytes(size_t n) {
        vector<line> v;
        v.reserve(n);
        for (size_t i = 0; i < n; ++i) {
            std::string t = "row " + std::to_string(i) + ": ";
            t.append(100 + i % 64 - t.size(), char('a' + i % 26));
            line x;
            x.id = int64_t(i);
            x.text = string(t);
            v.push_back(std::move(x));
        }
        io::buffer out;
        auto batch = office::record_batch::of(v).value();
        auto w = office::arrow_writer::create(io::writer(out), batch.schema()).value();
        (void)w.write(batch);
        (void)w.close();
        return bytes_of(out);
    }

    // Every batch and column of a file taken; with json, every row of it
    // made JSON: the rows seen
    size_t arrow_file(const string& data, bool json) {
        auto r = office::arrow_reader::from_bytes(held(data)).value();
        size_t rows = 0;
        for (auto& b : r.batches()) {
            for (size_t c = 0; c < b->column_count(); ++c) {
                auto col = b->column(c).value();
                if (json) {
                    for (size_t i = 0; i < col.size(); ++i) {
                        rows += col.to_json(i).has_value();
                    }
                } else {
                    rows += col.size();
                }
            }
        }
        return rows;
    }

    size_t arrow_to_json(const string& data) {
        auto r = office::arrow_reader::from_bytes(held(data)).value();
        size_t parts = 0;
        for (auto& b : r.batches()) {
            auto c = b->column(1).value();
            for (size_t i = 0; i < b->rows(); ++i) {
                parts += c.to_json(i)->size();
            }
        }
        return parts;
    }

    template<class F>
    double timed(double seconds, long& count, F&& f) {
        f();
        auto t0 = bench::Clock::now();
        count = 0;
        while (bench::seconds_since(t0) < seconds) {
            f();
            ++count;
        }
        return bench::seconds_since(t0);
    }
}

namespace {
    // A contiguous byte type of the program's own with resize: its bytes in
    // a std::vector (DESIGN 1515, round 4)
    struct OwnBytes {
        using value_type = std::byte;
        using iterator = std::byte*;
        using const_iterator = const std::byte*;

        std::vector<std::byte> v;

        std::byte* begin() {
            return v.data();
        }
        std::byte* end() {
            return v.data() + v.size();
        }
        const std::byte* begin() const {
            return v.data();
        }
        const std::byte* end() const {
            return v.data() + v.size();
        }
        std::byte* data() {
            return v.data();
        }
        const std::byte* data() const {
            return v.data();
        }
        size_t size() const {
            return v.size();
        }
        void resize(size_t n) {
            v.resize(n);
        }
        void push_back(std::byte b) {
            v.push_back(b);
        }
        void clear() {
            v.clear();
        }
    };

    template<class B>
    struct BlobInner {
        int64_t a = 0;
        B blob;

        void describe(field_list& f) {
            f.add("a", a);
            f.add("blob", blob);
        }
    };

    // in: a record by value (In = BlobInner<B>) or an optional's value
    template<class In>
    struct BlobRow {
        int64_t id = 0;
        In in;

        void describe(field_list& f) {
            f.add("id", id);
            f.add("in", in);
        }
    };

    template<class B>
    size_t blob_size(const BlobRow<BlobInner<B>>& r) {
        return r.in.blob.size();
    }

    template<class B>
    size_t blob_size(const BlobRow<optional<BlobInner<B>>>& r) {
        return r.in ? r.in->blob.size() : 0;
    }

    // Nanoseconds a row of rows_as into R, rounds times over the batch
    template<class R>
    double blob_rows(const office::record_batch& b, int rounds) {
        auto t0 = bench::Clock::now();
        size_t rows = 0;
        for (int r = 0; r < rounds; ++r) {
            for (auto& x : b.rows_as<R>()) {
                sink = sink + double(x ? blob_size(*x) : 0);
                ++rows;
            }
        }
        return bench::seconds_since(t0) / double(rows) * 1e9;
    }

    int own_bytes_case(int argc, char** argv) {
        using Lib = BlobRow<BlobInner<vector<byte>>>;
        using Own = BlobRow<BlobInner<OwnBytes>>;
        using LibOpt = BlobRow<optional<BlobInner<vector<byte>>>>;
        using OwnOpt = BlobRow<optional<BlobInner<OwnBytes>>>;
        const long n = argc > 3 ? std::atol(argv[3]) : 16;
        const long rows = argc > 4 ? std::atol(argv[4]) : 10000;
        const int rounds = argc > 5 ? std::atoi(argv[5]) : 5;
        if (n < 0 || rows < 1 || rounds < 1) {
            std::fprintf(stderr, "office: arrow_ownbytes from 0 bytes, rows and rounds from 1\n");
            return 2;
        }
        vector<Lib> data;
        vector<LibOpt> data_opt;
        for (long i = 0; i < rows; ++i) {
            Lib r;
            r.id = i;
            r.in.a = 5;
            for (long k = 0; k < n; ++k) {
                r.in.blob.push_back(byte(k * 31 + i));
            }
            LibOpt o;
            o.id = i;
            o.in = r.in;
            data.push_back(r);
            data_opt.push_back(o);
        }
        auto b = office::record_batch::of(data);
        auto bo = office::record_batch::of(data_opt);
        if (!b || !bo) {
            std::fprintf(stderr, "office: arrow_ownbytes made no batch\n");
            return 1;
        }
        // each type reads every row's blob back whole
        for (auto& x : b->rows_as<Own>()) {
            if (!x || blob_size(*x) != size_t(n)) {
                std::fprintf(stderr, "office: the program's own type does not read back\n");
                return 1;
            }
        }
        for (auto& x : bo->rows_as<OwnOpt>()) {
            if (!x || blob_size(*x) != size_t(n)) {
                std::fprintf(stderr, "office: the program's own type does not read back in an optional\n");
                return 1;
            }
        }
        double ns[4] = {};
        for (int r = -1; r < 3; ++r) {   // round -1 the warm-up, discarded
            const int c = r < 0 ? 1 : rounds;
            const double t[4] = {blob_rows<Lib>(*b, c), blob_rows<Own>(*b, c), blob_rows<LibOpt>(*bo, c), blob_rows<OwnOpt>(*bo, c)};
            for (int k = 0; k < 4 && r >= 0; ++k) {
                ns[k] += t[k];
            }
        }
        std::printf("office sgcl arrow_ownbytes bytes=%ld rows=%ld lib_ns=%.1f own_ns=%.1f libopt_ns=%.1f ownopt_ns=%.1f\n", n, rows, ns[0] / 3, ns[1] / 3,
                    ns[2] / 3, ns[3] / 3);
        return 0;
    }
}

namespace {
    // The bytes as an optional's own value: rows (id, blob), blob optional
    template<class B>
    struct OptBlobRow {
        int64_t id = 0;
        optional<B> blob;

        void describe(field_list& f) {
            f.add("id", id);
            f.add("blob", blob);
        }
    };

    // The control without bytes: rows (id, in: a struct of a, c)
    struct PlainInner {
        int64_t a = 0;
        int64_t c = 0;

        void describe(field_list& f) {
            f.add("a", a);
            f.add("c", c);
        }
    };

    // Nanoseconds a row of record_batch::of over rows, rounds times
    template<class R>
    double blob_batch(const vector<R>& rows, int rounds) {
        auto t0 = bench::Clock::now();
        for (int r = 0; r < rounds; ++r) {
            auto b = office::record_batch::of(rows);
            sink = sink + double(b ? b->rows() : 0);
        }
        return bench::seconds_since(t0) / double(rows.size() * size_t(rounds)) * 1e9;
    }

    int own_write_case(int argc, char** argv) {
        const long n = argc > 3 ? std::atol(argv[3]) : 16;
        const long rows = argc > 4 ? std::atol(argv[4]) : 10000;
        const int rounds = argc > 5 ? std::atoi(argv[5]) : 5;
        if (n < 0 || rows < 1 || rounds < 1) {
            std::fprintf(stderr, "office: arrow_ownwrite from 0 bytes, rows and rounds from 1\n");
            return 2;
        }
        vector<BlobRow<BlobInner<vector<byte>>>> lib;
        vector<BlobRow<BlobInner<OwnBytes>>> own;
        vector<OptBlobRow<vector<byte>>> libopt;
        vector<OptBlobRow<OwnBytes>> ownopt;
        vector<BlobRow<PlainInner>> plain;
        for (long i = 0; i < rows; ++i) {
            BlobRow<BlobInner<vector<byte>>> l;
            BlobRow<BlobInner<OwnBytes>> o;
            OptBlobRow<vector<byte>> lo;
            OptBlobRow<OwnBytes> oo;
            BlobRow<PlainInner> pl;
            l.id = o.id = lo.id = oo.id = pl.id = i;
            l.in.a = o.in.a = pl.in.a = 5;
            pl.in.c = i * 7;
            lo.blob.emplace();
            oo.blob.emplace();
            for (long k = 0; k < n; ++k) {
                const byte x = byte(k * 31 + i);
                l.in.blob.push_back(x);
                o.in.blob.push_back(x);
                lo.blob->push_back(x);
                oo.blob->push_back(x);
            }
            lib.push_back(l);
            own.push_back(o);
            libopt.push_back(lo);
            ownopt.push_back(oo);
            plain.push_back(pl);
        }
        // each pair makes the same batch
        auto bl = office::record_batch::of(lib);
        auto bo = office::record_batch::of(own);
        auto blo = office::record_batch::of(libopt);
        auto boo = office::record_batch::of(ownopt);
        if (!bl || !bo || !blo || !boo) {
            std::fprintf(stderr, "office: arrow_ownwrite made no batch\n");
            return 1;
        }
        // each pair's batch reads back to the library's rows
        size_t k = 0;
        for (auto& x : bo->rows_as<BlobRow<BlobInner<vector<byte>>>>()) {
            if (!x || k >= lib.size() || x->in.blob != lib[k].in.blob) {
                std::fprintf(stderr, "office: the program's own type makes another batch than the library's\n");
                return 1;
            }
            ++k;
        }
        k = 0;
        for (auto& x : boo->rows_as<OptBlobRow<vector<byte>>>()) {
            if (!x || k >= libopt.size() || !x->blob || *x->blob != *libopt[k].blob) {
                std::fprintf(stderr, "office: the program's own type in an optional makes another batch than the library's\n");
                return 1;
            }
            ++k;
        }
        if (bl->rows() != uint64_t(rows) || bo->rows() != uint64_t(rows) || blo->rows() != uint64_t(rows) || boo->rows() != uint64_t(rows)) {
            std::fprintf(stderr, "office: a batch of another row count\n");
            return 1;
        }
        double ns[5] = {};
        for (int r = -1; r < 3; ++r) {   // round -1 the warm-up, discarded
            const int c = r < 0 ? 1 : rounds;
            const double t[5] = {blob_batch(lib, c), blob_batch(own, c), blob_batch(libopt, c), blob_batch(ownopt, c), blob_batch(plain, c)};
            for (int k = 0; k < 5 && r >= 0; ++k) {
                ns[k] += t[k];
            }
        }
        std::printf("office sgcl arrow_ownwrite bytes=%ld rows=%ld lib_ns=%.1f own_ns=%.1f libopt_ns=%.1f ownopt_ns=%.1f plain_ns=%.1f\n", n, rows, ns[0] / 3,
                    ns[1] / 3, ns[2] / 3, ns[3] / 3, ns[4] / 3);
        return 0;
    }
}

int main(int argc, char** argv) {
    std::string variant = argc > 1 ? argv[1] : "sgcl";
    std::string op = argc > 2 ? argv[2] : "xlsx_read";
    if (variant != "sgcl") {
        std::fprintf(stderr, "variants: sgcl (the references: benchmarks/python/office.py)\n");
        return 2;
    }
    if (op == "dump") {
        std::string dir = argc > 3 ? argv[3] : ".";
        size_t n = argc > 4 ? size_t(std::atol(argv[4])) : 100000;
        auto rs = records(n);
        std::ofstream(dir + "/book.xlsx", std::ios::binary) << sheet_bytes(n, office::workbook_format::xlsx);
        std::ofstream(dir + "/data.avro", std::ios::binary) << avro_bytes(rs, office::avro_codec::deflate);
        std::ofstream(dir + "/data_null.avro", std::ios::binary) << avro_bytes(rs, office::avro_codec::null);
        std::ofstream(dir + "/data.arrow", std::ios::binary) << arrow_bytes(rs);
        std::ofstream(dir + "/data_zstd.arrow", std::ios::binary) << arrow_bytes(rs, office::arrow_compression::zstd);
        std::ofstream(dir + "/book-encrypted.xlsx", std::ios::binary) << sheet_bytes(n, office::workbook_format::xlsx, true);
        std::ofstream(dir + "/nested.arrow", std::ios::binary) << nested_bytes(n);
        std::ofstream(dir + "/text.arrow", std::ios::binary) << text_bytes(n);
        return 0;
    }
    if (op == "decrypt_file" || op == "encrypt_file") {
        if (argc < 6) {
            std::fprintf(stderr, "office sgcl %s <in> <out> <password>\n", op.c_str());
            return 2;
        }
        std::ifstream in(argv[3], std::ios::binary);
        const string data(std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>()));
        const crypto::secret_text pw{std::string_view(argv[5])};
        auto t0 = bench::Clock::now();
        auto r = op == "decrypt_file" ? office::decrypt_package(held(data), pw) : office::encrypt_package(held(data), pw);
        double t = bench::seconds_since(t0);
        if (!r) {
            std::fprintf(stderr, "%s\n", std::string(r.error().message().as_string_view()).c_str());
            return 1;
        }
        std::ofstream(argv[4], std::ios::binary).write(reinterpret_cast<const char*>(r->data()), std::streamsize(r->size()));
        std::printf("office sgcl %s: %.1f ms (%zu bytes in, %zu out)\n", op.c_str(), t * 1e3, data.size(), r->size());
        return 0;
    }
    if (op == "arrow_ownbytes") {
        return own_bytes_case(argc, argv);
    }
    if (op == "arrow_ownwrite") {
        return own_write_case(argc, argv);
    }
    if (op == "arrow_file" || op == "arrow_file_json") {
        if (argc < 4) {
            std::fprintf(stderr, "office sgcl %s <file> [seconds]\n", op.c_str());
            return 2;
        }
        std::ifstream in(argv[3], std::ios::binary);
        const string data(std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>()));
        const double seconds = argc > 4 ? std::atof(argv[4]) : 2;
        const size_t rows = arrow_file(data, op == "arrow_file_json");
        if (rows == 0) {
            std::fprintf(stderr, "%s: no rows read\n", argv[3]);
            return 1;
        }
        long count = 0;
        const double t = timed(seconds, count, [&] { sink = sink + double(arrow_file(data, op == "arrow_file_json")); });
        const double ns = t * 1e9 / double(count);
        std::printf("office sgcl %s file=%s rows=%zu: %.0f ns/op, %.2f ns/row\n", op.c_str(), argv[3], rows, ns, ns / double(rows));
        return 0;
    }
    size_t n = argc > 3 ? size_t(std::atol(argv[3])) : 100000;
    double seconds = argc > 4 ? std::atof(argv[4]) : 2;
    const size_t entries = argc > 5 ? size_t(std::atol(argv[5])) : 4;   // the map and list cases' entries a row
    long count = 0;
    double t = 0;
    bench::GcLine gc;
    if (op == "avro_letgo") {
        auto rs = records(1000);
        t = timed(seconds, count, [&] { sink = sink + double(avro_letgo(rs, n)); });
    } else if (op == "xlsx_letgo") {
        t = timed(seconds, count, [&] { sink = sink + double(xlsx_letgo(n)); });
    } else if (op == "xlsx_write" || op == "ods_write") {
        auto f = op == "xlsx_write" ? office::workbook_format::xlsx : office::workbook_format::ods;
        t = timed(seconds, count, [&] { sink = sink + double(sheet_bytes(n, f).size()); });
    } else if (op == "xlsx_read" || op == "ods_read") {
        const string data(sheet_bytes(n, op == "xlsx_read" ? office::workbook_format::xlsx : office::workbook_format::ods));
        t = timed(seconds, count, [&] { sink = sink + double(sheet_read(data)); });
    } else if (op == "xlsx_write_rows") {
        auto rs = opt_records(n);
        t = timed(seconds, count, [&] { sink = sink + double(records_bytes(rs).size()); });
    } else if (op == "xlsx_rows_as") {
        const string data(records_bytes(opt_records(n)));
        t = timed(seconds, count, [&] { sink = sink + double(records_read(data)); });
    } else if (op == "xlsx_encrypted_read" || op == "ods_whole_read" || op == "ods_entries_read") {
        auto f = op == "xlsx_encrypted_read" ? office::workbook_format::xlsx : office::workbook_format::ods;
        auto odf = op == "ods_entries_read" ? office::odf_encryption::per_entry : office::odf_encryption::whole_package;
        const string data(sheet_bytes(n, f, true, odf));
        t = timed(seconds, count, [&] { sink = sink + double(sheet_read(data, true)); });
    } else if (op == "agile_decrypt" || op == "agile_encrypt") {
        const string plain(sheet_bytes(n, office::workbook_format::xlsx));
        office::workbook_write_options o;
        o.spin_count = 1;
        const crypto::secret_text pw = password();
        auto enc = office::encrypt_package(held(plain), pw, o).value();
        if (op == "agile_decrypt") {
            t = timed(seconds, count, [&] { sink = sink + double(office::decrypt_package(enc.as_slice(), pw)->size()); });
        } else {
            t = timed(seconds, count, [&] { sink = sink + double(office::encrypt_package(held(plain), pw, o)->size()); });
        }
        double ns = t * 1e9 / double(count);
        std::printf("office sgcl %s n=%zu: %.0f ns/op, %.1f MB/s (package %zu bytes)\n", op.c_str(), n, ns, double(plain.size()) / ns * 1e3, plain.size());
        return 0;
    } else if (op == "odf_decrypt") {
        office::workbook_write_options o{.format = office::workbook_format::ods, .password = password(), .spin_count = 1};
        io::buffer out;
        {
            auto w = office::workbook_writer::create(io::writer(out), o).value();
            (void)w.add_sheet("S");
            for (size_t r = 0; r < n; ++r) {
                (void)w.write_row({double(r), double(r) * 1.5, double(r) / 3, double(r) + 0.25, double(r) * 2, string("text " + std::to_string(r)), string("x"),
                                   string("label"), r % 2 == 0, int64_t(r)});
            }
            (void)w.close();
        }
        const string enc(bytes_of(out));
        const crypto::secret_text pw = password();
        t = timed(seconds, count, [&] { sink = sink + double(office::decrypt_package(held(enc), pw)->size()); });
        double ns = t * 1e9 / double(count);
        std::printf("office sgcl %s n=%zu: %.0f ns/op, %.1f MB/s (package %zu bytes)\n", op.c_str(), n, ns, double(enc.size()) / ns * 1e3, enc.size());
        return 0;
    } else if (op == "xlsx_read_all" || op == "ods_read_all") {
        const string data(sheet_bytes(n, op == "xlsx_read_all" ? office::workbook_format::xlsx : office::workbook_format::ods));
        t = timed(seconds, count, [&] { sink = sink + double(sheet_read_all(data)); });
    } else if (op == "arrow_to_json" || op == "arrow_to_json_text") {
        const string data(op == "arrow_to_json" ? nested_bytes(n) : text_bytes(n));
        t = timed(seconds, count, [&] { sink = sink + double(arrow_to_json(data)); });
    } else if (op == "cfb_write" || op == "cfb_read") {
        auto make = [&] {
            encoding::compound_file_writer w;
            for (size_t i = 0; i < n; ++i) {
                (void)w.add_stream(string("dir" + std::to_string(i % 16) + "/stream " + std::to_string(i)), vector<std::byte>(100));
            }
            return w.to_bytes().value();
        };
        if (op == "cfb_write") {
            t = timed(seconds, count, [&] { sink = sink + double(make().size()); });
        } else {
            auto file = make();
            t = timed(seconds, count, [&] {
                auto f = encoding::compound_file::read(file.as_slice()).value();
                size_t bytes = 0;
                for (const auto& e : f.entries()) {
                    if (!e.storage) bytes += f.stream(e.path)->size();
                }
                sink = sink + double(bytes);
            });
        }
    } else if (op == "avro_write" || op == "avro_null_write") {
        auto rs = records(n);
        auto codec = op == "avro_write" ? office::avro_codec::deflate : office::avro_codec::null;
        t = timed(seconds, count, [&] { sink = sink + double(avro_bytes(rs, codec).size()); });
    } else if (op == "avro_read" || op == "avro_null_read") {
        std::string data = avro_bytes(records(n), op == "avro_read" ? office::avro_codec::deflate : office::avro_codec::null);
        t = timed(seconds, count, [&] { sink = sink + double(avro_read(data)); });
    } else if (op == "avro_resolved_read") {
        std::string data = avro_bytes(records(n), office::avro_codec::deflate);
        encoding::avro_schema reader{string(AvroReader)};
        t = timed(seconds, count, [&] { sink = sink + double(avro_read(data, &reader)); });
    } else if (op == "arrow_of") {
        auto rs = records(n);
        t = timed(seconds, count, [&] { sink = sink + double(office::record_batch::of(rs)->rows()); });
    } else if (op == "arrow_of_nested") {
        auto rs = nested_records(n);
        t = timed(seconds, count, [&] { sink = sink + double(office::record_batch::of(rs)->rows()); });
    } else if (op == "arrow_of_map_records") {
        auto rs = map_records<map_rec>(n, entries);
        t = timed(seconds, count, [&] { sink = sink + double(office::record_batch::of(rs)->rows()); });
    } else if (op == "arrow_of_sorted_map_records") {
        auto rs = map_records<sorted_map_rec>(n, entries);
        t = timed(seconds, count, [&] { sink = sink + double(office::record_batch::of(rs)->rows()); });
    } else if (op == "arrow_of_map_labels") {
        auto rs = map_records<hmap_of<label_rec>, label_rec>(n, entries);
        t = timed(seconds, count, [&] { sink = sink + double(office::record_batch::of(rs)->rows()); });
    } else if (op == "arrow_of_sorted_map_labels") {
        auto rs = map_records<smap_of<label_rec>, label_rec>(n, entries);
        t = timed(seconds, count, [&] { sink = sink + double(office::record_batch::of(rs)->rows()); });
    } else if (op == "arrow_of_list_labels") {
        auto rs = list_records<list_of<label_rec>, label_rec>(n, entries);
        t = timed(seconds, count, [&] { sink = sink + double(office::record_batch::of(rs)->rows()); });
    } else if (op == "arrow_of_list_records") {
        auto rs = list_records<list_rec>(n, entries);
        t = timed(seconds, count, [&] { sink = sink + double(office::record_batch::of(rs)->rows()); });
    } else if (op == "arrow_of_list_numbers") {
        auto rs = list_numbers(n, entries);
        t = timed(seconds, count, [&] { sink = sink + double(office::record_batch::of(rs)->rows()); });
    } else if (op == "arrow_write") {
        auto rs = records(n);
        t = timed(seconds, count, [&] { sink = sink + double(arrow_bytes(rs).size()); });
    } else if (op == "arrow_zstd") {
        const string data(arrow_bytes(records(n), office::arrow_compression::zstd));
        t = timed(seconds, count, [&] { sink = sink + double(arrow_read(data, 1)); });
    } else if (op == "arrow_rows_as") {
        const string data(arrow_bytes(records(n)));
        t = timed(seconds, count, [&] { sink = sink + double(arrow_rows_as(data)); });
    } else if (op == "arrow_rows_as_described") {
        const string data(described_bytes(n));
        t = timed(seconds, count, [&] { sink = sink + double(described_rows_as(data)); });
    } else if (op == "arrow_read" || op == "arrow_read_calls" || op == "arrow_numbers") {
        const string data(arrow_bytes(records(n)));
        int texts = op == "arrow_read" ? 1 : op == "arrow_read_calls" ? 2 : 0;
        t = timed(seconds, count, [&] { sink = sink + double(arrow_read(data, texts)); });
    } else {
        std::fprintf(stderr, "unknown op %s\n", op.c_str());
        return 2;
    }
    double ns = t * 1e9 / double(count);
    if (op.starts_with("arrow_of_map") || op.starts_with("arrow_of_sorted") || op.starts_with("arrow_of_list")) {   // the map and list cases
        std::printf("office sgcl %s n=%zu entries=%zu: %.0f ns/op, %.1f ns/row, %.2f ns/entry\n", op.c_str(), n, entries, ns, ns / double(n),
                    ns / double(n * entries));
    } else {
        std::printf("office sgcl %s n=%zu: %.0f ns/op, %.1f ns/row\n", op.c_str(), n, ns, ns / double(n));
    }
    gc.print(op.c_str(), double(count + 1) * double(n));
    return 0;
}
