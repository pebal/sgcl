//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// stencil_set and html_stencil_set on any input (DESIGN 614). The first byte
// picks the kind (bit 0: html) and the data; the rest is files parted by
// 0x1E, each a name, 0x1F and its source (a file without 0x1F is named by its
// number). What must hold:
//   - parse answers a set or an error; an error names one of the files (or
//     none) and its offset lies in that file's source;
//   - every name a set lists (at most 64 of them, spread over the list)
//     renders within small limits (64 KiB, 2^16 steps, the default depth),
//     twice alike, render_to telling render's size; a render of a name the
//     set does not hold is an error. Where a source calls a template (it
//     says "template" or "block"), at most 8 names are rendered and only
//     the first two of them twice and through render_to: a render that
//     calls may hold the render's room up to its bound (8192 open blocks
//     and 4 a step of the program, CallRoomFloor in src/txt/stencil_state.h:
//     6.2 MB of managed memory at the floor in ranges over a mapping, up to
//     51 MB past it within 2^16 steps), which the memory mode counts at
//     every render (tests/fuzz/memory_bounds.txt). The cost in
//     coverage: in a set with calls, a name between the 8 is rendered only
//     where a rendered name calls it, and the repeats and render_to's size
//     are checked on two names of the input, not on every one;
//   - an html set's page holds no element of the data's own (<zzevil>, in
//     every text of the data) unless a source wrote that name: a field never
//     opens a tag, whatever template it is called from.
// Built with libFuzzer: tests/fuzz/run.sh tests/txt/fuzz/stencil_set_fuzz.cpp 300
#include <sgcl/txt/txt.h>
#include <tests/fuzz/memory.h>

#include <cstdint>
#include <string>
#include <string_view>

namespace {
    using namespace sgcl;

    void check(bool ok) {
        if (!ok) {
            __builtin_trap();
        }
    }

    txt::value data_of(uint8_t pick) {
        txt::object self;
        self.set("name", txt::value("<zzevil>"));
        self.set("self", self);
        txt::value rich = txt::object{
            {"a", "<zzevil>&\"'</zzevil>"},
            {"n", 42},
            {"t", true},
            {"xs", txt::list{1, "<zzevil>", txt::list{txt::object{{"kids", txt::list{}}}}}},
            {"m", txt::object{{"k", "<zzevil>"}, {"kids", txt::list{txt::object{{"kids", txt::list{}}}}}}},
            {"loop", self},
        };
        switch (pick % 3) {
            case 0: return rich;
            case 1: return txt::value();
            default: return txt::list{rich, "<zzevil>"};
        }
    }

    template<class Set>
    void rendering(const Set& set, const txt::value& data, bool html, std::string_view input) {
        const txt::stencil_options small{.max_output = 1 << 16, .max_steps = 1 << 16};
        // at most 64 of its names, spread over them: each render may walk
        // 2^16 steps, and a shared file of 10 000 defines is 10 000 names
        // (the seed large-review-shared-chain ran past the 5 s timeout); at
        // most 8 where a source calls, the repeats on the first two (the
        // header says why)
        const bool calls = input.find("template") != std::string_view::npos ||
                           input.find("block") != std::string_view::npos;
        const size_t most = calls ? 8 : 64;
        const size_t repeated = calls ? 2 : most;
        const auto names = set.names();
        const size_t every = names.size() / most + 1;
        size_t rendered = 0;
        for (size_t k = 0; k < names.size(); k += every, ++rendered) {
            const auto& name = names[k];
            auto page = set.render(name, data, small);
            if (rendered < repeated) {
                auto again = set.render(name, data, small);
                check(page.has_value() == again.has_value());
                if (page) {
                    sgcl_fuzz::output(again->size());
                    check(*page == *again);
                }
            }
            if (!page) {
                check(!page.error().message().empty());
                continue;
            }
            sgcl_fuzz::output(page->size());
            check(page->size() <= (1u << 16));
            if (rendered < repeated) {
                auto sized = set.render_to(slice<char>(), name, data, small);
                check(sized.has_value() && *sized == page->size());
            }
            if (html && input.find("zzevil") == std::string_view::npos) {
                auto doc = txt::html_document::parse(*page);
                check(doc.root().elements(string("zzevil")).empty());
            }
        }
        check(!set.render(string("\x01no such name"), data, small).has_value());
    }
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* bytes, size_t size) {
    if (size < 1 || size > (size_t(1) << 20)) {
        return 0;
    }
    const uint8_t mode = bytes[0];
    const bool html = mode & 1;
    std::string_view input(reinterpret_cast<const char*>(bytes + 1), size - 1);
    txt::stencil_files files;
    size_t at = 0, count = 0;
    while (at <= input.size() && count < 64) {
        size_t end = input.find('\x1E', at);
        if (end == std::string_view::npos) {
            end = input.size();
        }
        std::string_view one = input.substr(at, end - at);
        size_t sep = one.find('\x1F');
        string name = sep == std::string_view::npos ? string(std::to_string(count)) : string(one.substr(0, sep));
        string source(sep == std::string_view::npos ? one : one.substr(sep + 1));
        files.insert_or_assign(name, source);
        at = end + 1;
        ++count;
    }
    auto check_error = [&](const txt::stencil_error& e) {
        check(!e.message().empty());
        if (!e.file().empty()) {
            auto f = files.find(e.file());
            check(f != files.end());
            check(e.offset() <= f->second.size());
        }
    };
    txt::value data = data_of(mode >> 1);
    if (html) {
        auto set = txt::html_stencil_set::parse(files);
        if (!set) {
            check_error(set.error());
            return 0;
        }
        rendering(*set, data, true, input);
    } else {
        auto set = txt::stencil_set::parse(files);
        if (!set) {
            check_error(set.error());
            return 0;
        }
        rendering(*set, data, false, input);
    }
    return 0;
}
