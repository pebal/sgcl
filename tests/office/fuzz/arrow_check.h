//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// What the Arrow harnesses share: a reader's batches dumped cell by cell
// (each cell's JSON text, reported as output four times its size), or
// nothing when a batch is refused.
#pragma once

#include <sgcl/office.h>
#include <tests/fuzz/memory.h>

#include <cstring>
#include <optional>
#include <stdexcept>
#include <string>

namespace arrow_fuzz {
    inline sgcl::office::arrow_read_options limits() {
        sgcl::office::arrow_read_options o;
        o.max_metadata = 1u << 20;
        o.max_body = 1u << 22;
        // 1000, not the default 2^15: with it every small message of an input may make
        // max_body, and the dump keeps every batch's cells as JSON text (a boolean's bit
        // 6 bytes of it): the harness's own text past libFuzzer's RSS limit, not the
        // library's memory. The ratio's check is the same code at any value
        o.max_ratio = 1000;
        o.max_depth = 16;
        return o;
    }

    // Every cell's JSON, a line each; nullopt when a batch, a column or a
    // value is refused (an error value: the input's). The batches are kept
    // in `kept` (when given), for a writer. Nothing reading the input throws
    // (the re-review's R1): an exception escaping is a defect, as is a
    // refusal of the bulk view of a column taken from offsets validated
    // (arrow_read_options::validate_offsets; without it, texts() checks the
    // order and may refuse). The bulk views agree with text(i) / bytes(i),
    // by [i] and by their iterators
    inline std::optional<std::string> dump(const sgcl::office::arrow_reader& r, sgcl::vector<sgcl::office::record_batch>* kept, bool validated = true) {
        std::string out;
        for (auto& b : r.batches()) {
            if (!b) {
                return std::nullopt;
            }
            for (size_t c = 0; c < b->column_count(); ++c) {
                auto taken = b->column(c);   // its values checked: a refusal is the file's
                if (!taken) {
                    return std::nullopt;
                }
                auto& col = *taken;
                for (uint64_t i = 0; i < b->rows(); ++i) {
                    auto j = col.to_json(i);
                    if (!j) {
                        return std::nullopt;   // past 2^26 parts
                    }
                    auto text = j->to_string();
                    sgcl_fuzz::output(text.size() * 4 + 24);
                    out.append(text.data(), text.size());
                    out += '\n';
                }
                auto same = [](const auto& all, auto&& one_at) {
                    uint64_t i = 0;
                    for (auto v : all) {
                        auto one = one_at(i);
                        auto w = all[i];
                        if (v.size() != one.size() || w.size() != one.size() ||
                            (one.size() && (std::memcmp(v.data(), one.data(), one.size()) != 0 || std::memcmp(w.data(), one.data(), one.size()) != 0))) {
                            __builtin_trap();
                        }
                        ++i;
                    }
                    if (i != all.size() || all.empty() != (i == 0)) {
                        __builtin_trap();
                    }
                };
                auto t = col.field().type;
                if (!col.field().dictionary && (t == sgcl::office::arrow_type::utf8 || t == sgcl::office::arrow_type::large_utf8)) {
                    auto all = col.texts();
                    if (!all) {
                        if (validated) {
                            __builtin_trap();
                        }
                        return std::nullopt;
                    }
                    same(*all, [&](uint64_t i) { return col.text(i); });
                } else if (!col.field().dictionary && (t == sgcl::office::arrow_type::binary || t == sgcl::office::arrow_type::large_binary)) {
                    auto all = col.binaries();
                    if (!all) {
                        if (validated) {
                            __builtin_trap();
                        }
                        return std::nullopt;
                    }
                    same(*all, [&](uint64_t i) { return col.bytes(i); });
                }
            }
            out += "--\n";
            if (kept) {
                kept->push_back(*b);
            }
        }
        return out;
    }
}
