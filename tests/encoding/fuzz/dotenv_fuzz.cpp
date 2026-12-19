//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// encoding::dotenv on any text. The first byte picks the options (expansion,
// the environment, the size of the values); the rest is the text. What must hold: a text read writes
// a text that reads back (expansion on: the writer escapes every '$') to the
// same entries and writes the same text again; the typed lookups of every
// entry read without a fault; a text refused is refused at a place within it.
// Built with libFuzzer (tests/fuzz/run.sh tests/encoding/fuzz/dotenv_fuzz.cpp)
// or replayed by the library's own driver (tests/fuzz/driver.cpp).
// The options byte's top bits ask for the check of the text bound and of
// the stream form (tests/encoding/fuzz/stream_bound.h, DESIGN 1456).
#include <sgcl/encoding/encoding.h>
#include <tests/fuzz/memory.h>
#include <tests/encoding/fuzz/stream_bound.h>

#include <cstdint>
#include <cstdio>
#include <string>
#include <string_view>

namespace {
    using namespace sgcl;
    using namespace sgcl::encoding;

    void check(bool ok) {
        if (!ok) {
            __builtin_trap();
        }
    }
}

namespace {
    // The bytes of the values a parse made in all, a value replaced by a
    // later line of its key too (the memory mode's unit, tests/fuzz/
    // memory_bounds.txt; max_size counts them so, DESIGN 581): the least
    // max_size the text passes with, found by the harness (unmetered)
    size_t made(std::string_view text, dotenv::options o) {
        sgcl_fuzz::unmetered off;
        size_t lo = 0, hi = o.max_size;
        while (lo < hi) {
            o.max_size = lo + (hi - lo) / 2;
            if (dotenv::parse(text, o)) {
                hi = o.max_size;
            } else {
                lo = o.max_size + 1;
            }
        }
        return lo;
    }

    // The values a refused parse made before its error: those of the lines
    // before the error's (a few lines further back past a value of more
    // lines), else max_size, which bounds them
    size_t made_before(std::string_view text, size_t at, const dotenv::options& o) {
        size_t end = at;
        for (int tries = 0; tries < 4; ++tries) {
            end = end == 0 ? std::string_view::npos : text.rfind('\n', end - 1);
            if (end == std::string_view::npos) {
                return 0;
            }
            const std::string_view before = text.substr(0, end + 1);
            bool passes;
            {
                sgcl_fuzz::unmetered off;
                passes = bool(dotenv::parse(before, o));
            }
            if (passes) {
                return made(before, o);
            }
        }
        return o.max_size;
    }
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    if (size < 1 || size > (size_t(1) << 20)) {   // inputs up to 1 MiB (DESIGN 566 point 3: SGCL_FUZZ_MAX_LEN reaches them)
        return 0;
    }
    dotenv::options o;
    o.expand = !(data[0] & 1);
    o.use_environment = data[0] & 2;
    o.max_size = (data[0] & 4) ? 4096 : size_t(1) << 20;   // doubling expansions stop soon
    // the input where libFuzzer lies it, a buffer of exactly its size: the
    // parse reads the caller's characters as they are (RULES 7, DESIGN 969)
    const std::string_view text(reinterpret_cast<const char*>(data + 1), size - 1);
    // the text bound (DESIGN 1456): asked by the options byte's top bit
    if (sgcl_fuzz_stream::asked(data[0])) {
        sgcl_fuzz_stream::check_bound(
            data[0], text,
            [&]<class In>(const In& in, size_t max) {
                dotenv::options b = o;
                b.max_text_size = max;
                return dotenv::parse(in, b);
            },
            [](const dotenv& a, const dotenv& b) { return a == b; }, check);
    }
    auto v = dotenv::parse(text, o);
    if (!v) {
        check(v.error().offset() <= text.size());
        if (v.error().code() == encoding::errc::limit_exceeded) {
            sgcl_fuzz::output(o.max_size);   // the expansions made reached max_size before the refusal
        } else if (o.expand) {
            sgcl_fuzz::output(made_before(text, v.error().offset(), o));
        }
        return 0;
    }
    // What the parse made, which its memory follows (the memory mode's unit,
    // tests/fuzz/memory_bounds.txt): the values, which ${...} expands past
    // the text up to max_size (A=$A$A doubles a line), then what the writer
    // writes and what reads back
    size_t produced = 0;
    for (const auto& m : v->members()) {
        produced += m.key.size() + m.value.size();
    }
    sgcl_fuzz::output(o.expand ? made(text, o) : produced);
    for (const auto& m : v->members()) {
        check(v->contains(m.key));
        (void)v->get_int(m.key);
        (void)v->get_double(m.key);
        (void)v->get_bool(m.key);
    }
    auto written = v->to_string();
    sgcl_fuzz::output(written.size());
    auto back = dotenv::parse(written);
    if (back) {
        sgcl_fuzz::output(produced);   // the same entries again
    }
    if (!back || !(*back == *v)) {
        std::fprintf(stderr, "written:\n%s\n%s\n", written.data(), back ? "differs" : back.error().message().data());
    }
    check(back && *back == *v);
    check(back->to_string() == written);
    return 0;
}
