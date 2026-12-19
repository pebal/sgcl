//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The Avro container reader on any bytes (the first byte chooses: the input
// whole, or a header made here with one of the codecs and the input as the
// blocks after it): every record read as json under the limits; a file
// that reads whole is written again with its schema and codec, in blocks of
// a size the input picks, and read back to the same records, once by one
// generator and once by two of one reader in turn. A header made here with
// the null or the deflate codec reads the same records with a block of no
// records put before the input's blocks and after them (DESIGN 842: an
// empty block is passed over, not taken for the end); the seeds hold empty
// blocks between full ones.
//
//   tests/fuzz/run.sh tests/office/fuzz/avro_file_fuzz.cpp 300
#include <sgcl/office.h>
#include <tests/fuzz/input.h>
#include <tests/fuzz/memory.h>

#include <algorithm>
#include <string>

namespace {
    using namespace sgcl;

    void put_long(std::string& out, int64_t v) {
        uint64_t z = (uint64_t(v) << 1) ^ uint64_t(v >> 63);
        while (z >= 0x80) {
            out += char(uint8_t(z) | 0x80);
            z >>= 7;
        }
        out += char(uint8_t(z));
    }

    void put_bytes(std::string& out, std::string_view b) {
        put_long(out, int64_t(b.size()));
        out.append(b);
    }
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    if (size < 2) {
        return 0;
    }
    std::string file;
    static const char* codecs[] = {"null", "deflate", "snappy", "zstandard", "bzip2", "xz"};
    static const char* schemas[] = {R"("long")", R"({"type":"record","name":"R","fields":[{"name":"a","type":["null","string"]},{"name":"b","type":{"type":"array","items":"int"}}]})"};
    if (data[0] & 1) {
        file.assign(reinterpret_cast<const char*>(data) + 1, size - 1);
    } else {
        file = std::string("Obj\x01", 4);
        put_long(file, 2);
        put_bytes(file, "avro.schema");
        put_bytes(file, schemas[(data[0] >> 1) & 1]);
        put_bytes(file, "avro.codec");
        put_bytes(file, codecs[(data[1] % 6)]);
        file += '\0';
        file += std::string(16, 'S');
        file.append(reinterpret_cast<const char*>(data) + 2, size - 2);
    }
    encoding::avro_options o;
    o.max_bytes = 1u << 20;
    o.max_items = 1u << 16;
    const sgcl_fuzz::exact in_bytes(file);
    io::buffer in(in_bytes.bytes());
    auto r = office::avro_file_reader::open(in, o);
    if (!r) {
        return 0;
    }
    vector<encoding::json> records;
    for (auto& j : r->read_json()) {
        if (!j) {
            return 0;
        }
        sgcl_fuzz::output(j->to_string().size() * 4 + 24);
        records.push_back(*j);
    }
    // a block of no records first and last: the same records (the null
    // codec's is no bytes, deflate's RFC 1951's empty stream, a final
    // fixed-Huffman block holding only the end code: 03 00)
    if (!(data[0] & 1) && data[1] % 6 < 2) {
        const size_t head = file.size() - (size - 2);
        std::string empty = data[1] % 6 == 0 ? std::string("\0\0", 2) : std::string("\0\x04\x03\0", 4);
        empty += std::string(16, 'S');
        std::string wrapped = file.substr(0, head) + empty + file.substr(head) + empty;
        sgcl_fuzz::output(wrapped.size());
        const sgcl_fuzz::exact wrapped_bytes(wrapped);
        io::buffer wrapped_in(wrapped_bytes.bytes());
        auto rw = office::avro_file_reader::open(wrapped_in, o);
        if (!rw) {
            __builtin_trap();
        }
        size_t k = 0;
        for (auto& j : rw->read_json()) {
            if (!j || k >= records.size() || !(*j == records[k])) {
                __builtin_trap();
            }
            ++k;
        }
        if (k != records.size()) {
            __builtin_trap();
        }
    }
    // written again: the same records
    auto metadata = r->metadata();   // a copy: its iterators live with it
    auto codec_entry = metadata.find(string("avro.codec"));
    office::avro_codec codec = office::avro_codec::null;
    if (codec_entry != metadata.end()) {
        std::string_view name(reinterpret_cast<const char*>(codec_entry->second.data()), codec_entry->second.size());
        for (int i = 0; i < 6; ++i) {
            if (name == codecs[i]) {
                codec = office::avro_codec(i);
            }
        }
    }
    io::buffer out;
    office::avro_write_options wo;
    wo.codec = codec;
    wo.block_bytes = 1 + size % 4096;
    auto w = office::avro_file_writer::create(out, r->schema(), wo);
    if (!w) {
        __builtin_trap();
    }
    for (auto& j : records) {
        if (!w->write_json(j)) {
            __builtin_trap();
        }
    }
    if (!w->close()) {
        __builtin_trap();
    }
    sgcl_fuzz::output(out.size());
    io::buffer back_in(out.data());
    auto back = office::avro_file_reader::open(back_in, o);
    if (!back) {
        __builtin_trap();
    }
    size_t k = 0;
    for (auto& j : back->read_json()) {
        if (!j || k >= records.size() || !(*j == records[k])) {
            __builtin_trap();
        }
        ++k;
    }
    if (k != records.size()) {
        __builtin_trap();
    }
    // read back by two generators of one reader in turn (DESIGN 841): each
    // holds its block's bytes while the other reads the next block; together
    // they give the records, each once (every block goes to the one that
    // asked for it, so the order is theirs: compared sorted)
    sgcl_fuzz::output(out.size());
    io::buffer twice_in(out.data());
    auto twice = office::avro_file_reader::open(twice_in, o);
    if (!twice) {
        __builtin_trap();
    }
    auto g1 = twice->read_json();
    auto g2 = twice->read_json();
    vector<string> seen;
    bool end1 = false, end2 = false;
    while (!end1 || !end2) {
        for (auto* g : {&g1, &g2}) {
            bool& end = g == &g1 ? end1 : end2;
            if (end) {
                continue;
            }
            if (!g->next()) {
                end = true;
                continue;
            }
            auto& j = g->value();
            if (!j) {
                __builtin_trap();
            }
            seen.push_back(j->to_string());
        }
    }
    if (seen.size() != records.size()) {
        __builtin_trap();
    }
    vector<string> want;
    for (auto& j : records) {
        want.push_back(j.to_string());
    }
    std::sort(seen.begin(), seen.end());
    std::sort(want.begin(), want.end());
    if (seen != want) {
        __builtin_trap();
    }
    return 0;
}
