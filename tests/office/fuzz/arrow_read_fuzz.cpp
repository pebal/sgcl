//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The Arrow IPC reader on any bytes (the first byte chooses: the rest as a
// file or a stream in memory, or as a stream read from an io::reader): the
// schema, every batch and every cell as JSON under the limits, or a
// refusal; a file read in memory reads the same batches by their index.
//
//   tests/fuzz/run.sh tests/office/fuzz/arrow_read_fuzz.cpp 60
#include <tests/office/fuzz/arrow_check.h>
#include <tests/fuzz/input.h>

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    using namespace sgcl;
    if (size < 1) {
        return 0;
    }
    const sgcl_fuzz::exact rest(data + 1, size - 1);
    auto o = arrow_fuzz::limits();
    o.validate_offsets = (data[0] & 2) == 0;
    if (data[0] & 1) {
        io::buffer in(rest.bytes());
        auto r = office::arrow_reader::stream(in, o);
        if (r) {
            (void)arrow_fuzz::dump(*r, nullptr, o.validate_offsets);
        }
        return 0;
    }
    auto r = office::arrow_reader::from_bytes(rest.bytes(), o);
    if (!r) {
        return 0;
    }
    auto all = arrow_fuzz::dump(*r, nullptr, o.validate_offsets);
    if (r->batch_count() && all) {
        // by index: the same cells (each read again: a value the first pass
        // read without throwing reads the same)
        std::string again;
        for (size_t i = 0; i < r->batch_count(); ++i) {
            auto b = r->batch(i);
            if (!b) {
                __builtin_trap();
            }
            for (size_t c = 0; c < b->column_count(); ++c) {
                auto col = b->column(c);
                if (!col) {
                    __builtin_trap();   // taken in the first pass
                }
                for (uint64_t k = 0; k < b->rows(); ++k) {
                    auto j = col->to_json(k);
                    if (!j) {
                        __builtin_trap();
                    }
                    auto text = j->to_string();
                    again.append(text.data(), text.size());
                    again += '\n';
                }
            }
            again += "--\n";
        }
        if (again != *all) {
            __builtin_trap();
        }
    }
    return 0;
}
