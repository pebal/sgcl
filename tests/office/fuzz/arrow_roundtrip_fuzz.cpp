//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// Arrow IPC read, written, read again: the rest of the input read (a file
// or a stream); when every batch reads, they are written again with the
// schema (the first byte chooses file or stream and the body compression)
// and read back to the same cells (read(write(x)) == x).
//
//   tests/fuzz/run.sh tests/office/fuzz/arrow_roundtrip_fuzz.cpp 60
#include <tests/office/fuzz/arrow_check.h>
#include <tests/fuzz/input.h>

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    using namespace sgcl;
    if (size < 1) {
        return 0;
    }
    const sgcl_fuzz::exact rest(data + 1, size - 1);
    auto o = arrow_fuzz::limits();
    auto r = office::arrow_reader::from_bytes(rest.bytes(), o);
    if (!r) {
        return 0;
    }
    vector<office::record_batch> batches;
    auto first = arrow_fuzz::dump(*r, &batches);
    if (!first) {
        return 0;
    }
    io::buffer out;
    office::arrow_write_options wo;
    wo.file = (data[0] & 1) != 0;
    wo.compression = office::arrow_compression((data[0] >> 1) % 3);
    auto w = office::arrow_writer::create(out, r->schema(), wo);
    if (!w) {
        __builtin_trap();
    }
    for (auto& b : batches) {
        if (!w->write(b)) {
            __builtin_trap();
        }
    }
    if (!w->close()) {
        __builtin_trap();
    }
    sgcl_fuzz::output(out.size());
    o.max_body = 1u << 24;   // a body written without compression may be larger than the one read
    auto back = office::arrow_reader::from_bytes(out.data(), o);
    if (!back) {
        __builtin_trap();
    }
    auto second = arrow_fuzz::dump(*back, nullptr);
    if (!second || *second != *first) {
        __builtin_trap();
    }
    return 0;
}
