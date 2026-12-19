//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The FlatBuffers reader of the Arrow IPC (src/encoding/detail/flatbuffers.h)
// on any bytes, with no schema: from the root, every field id 0..7 of a
// table read as each thing it could be (scalars of every width, a string, a
// vector of scalars and of tables, a table), the tables found walked the
// same way from an explicit stack; the budget of tables (the input's size
// / 4 + 16) ends the walk of any DAG; nothing is read outside the input
// (the input in memory of its own: a sanitizer's finding otherwise).
//
//   tests/fuzz/run.sh tests/encoding/fuzz/flatbuffers_verify_fuzz.cpp 60
#include <src/encoding/detail/flatbuffers.h>   // the library's, DESIGN 571
#include <tests/fuzz/input.h>
#include <tests/fuzz/memory.h>

#include <string_view>
#include <vector>

using namespace sgcl::encoding::detail;

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    std::vector<uint8_t> copy(data, data + size);
    FbBuffer buf(copy.data(), copy.size(), uint64_t(size) / 4 + 16);
    std::vector<FbTable> stack;
    if (auto root = FbTable::root(buf)) {
        stack.push_back(root);
    }
    uint64_t sum = 0;
    while (!stack.empty()) {
        FbTable t = stack.back();
        stack.pop_back();
        for (uint32_t id = 0; id < 8; ++id) {
            sum += t.scalar<uint8_t>(id, 0) + uint64_t(t.scalar<int16_t>(id, 0)) + uint64_t(t.scalar<int32_t>(id, 0)) + uint64_t(t.scalar<int64_t>(id, 0));
            std::string_view s;
            if (t.string(id, s)) {
                sum += s.size();
            }
            if (auto v = t.vector(id, 8)) {
                for (uint32_t i = 0; i < v.size() && i < 64; ++i) {
                    sum += v.scalar<uint64_t>(i);
                }
            }
            if (uint64_t at = t.structure(id, 16)) {
                sum += buf.load<uint64_t>(at + 8);
            }
            if (auto v = t.vector(id, 4)) {
                for (uint32_t i = 0; i < v.size(); ++i) {
                    if (v.string(i, s)) {
                        sum += s.size();
                    }
                    if (auto c = v.table(i)) {
                        stack.push_back(c);
                    } else if (buf.failed) {
                        break;
                    }
                }
            }
            if (auto c = t.table(id)) {
                stack.push_back(c);
            }
        }
    }
    sgcl_fuzz::output(size_t(sum & 1));
    return 0;
}
