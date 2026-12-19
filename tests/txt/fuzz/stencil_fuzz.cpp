//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// txt::stencil over a source from outside, without an oracle: Go's
// text/template is one only over the subset tools/stencil_oracle.go asks,
// and the fuzzer's sources are not that. The first byte picks the data the
// page is rendered over; the rest is the source. What must hold:
//   - parse answers a template or an error, never anything else, and
//     parses says which; the error's place is in the source, its line one
//     more than the line feeds before it and its column one more than the
//     bytes since the last of them, and it has a reason;
//   - a template keeps its source, and one with no action in it is a
//     single step (none when empty) that renders as itself;
//   - a render is total over the data (it throws nothing, the six
//     functions throwing nothing), and the same twice; render_to reports
//     the size render writes, with no room, with a little and with all of
//     it, and writes the page's first bytes into what it is lent;
//   - a page of a source and data that are UTF-8 is UTF-8 (a field cut on
//     a cluster, {:c} of a number no character holds a dropped letter);
//   - a render within stencil_options whose max_output is the page's size
//     writes the same page, and render_to the same size; one byte less, or
//     no steps at all for a template that has some, is a stencil_error;
//   - a value of the program through a view (render (3); the first byte's
//     high bit, DESIGN 1522): its page is the page of the same data built
//     as a value by hand; and when a getter the walk runs changes the value
//     (a vector grown, shifted or cleared, a deque grown, an optional
//     emptied, a map's other entries erased, a map cleared with the entry
//     being read, at a read the input picks),
//     the render is a page or a logic_error, never a read of what the
//     change destroyed (the sanitizers').
// A source that calls templates is rendered plainly only where the small
// limits let it through first (its calls may branch past any run's time).
// The pages are kept small: the lists of the data are short and a source
// with more than four ranges or a number of four digits (a width of
// thousands of columns) is rendered only within small limits, so that the
// time goes into sources and not into writing out the same page many
// times, and the limits are what stops such a page.
// The source is read where libFuzzer put it (the input's tail, never a
// managed copy) by the reader stencil::parse forwards to.
// A page is what the source and the data make of it (four nested ranges of
// a padded field are 256 fields of 998 columns from 162 bytes: the fuzzing
// of 2026-10-13), so the memory is bounded per byte of the input and of the
// pages rendered (sgcl_fuzz::output; tests/fuzz/memory_bounds.txt), the
// harness's own copy of a page left out of the count.
// Built with libFuzzer:
//   tests/fuzz/run.sh tests/txt/fuzz/stencil_fuzz.cpp 300
#include <sgcl/core/deque.h>
#include <sgcl/core/mapper.h>
#include <sgcl/core/sorted_map.h>
#include <sgcl/txt/txt.h>
#include <tests/fuzz/memory.h>

#include <cstdint>
#include <stdexcept>
#include <cstring>
#include <string>
#include <string_view>

namespace {
    using namespace sgcl;

    void check(bool ok) {
        if (!ok) {
            __builtin_trap();
        }
    }

    // The shapes a value takes, every one of them, with names a source
    // may guess: text that needs escaping, a number of each kind, the
    // truths, nothing, lists empty and not, mappings nested, and a
    // mapping that holds itself
    txt::value data_of(uint8_t pick) {
        txt::object self;
        self.set("name", txt::value("loop"));
        self.set("self", self);
        txt::value rich = txt::object{
            {"a", "<b>&\"'</b>"},
            {"s", "żółć 日本 \U0001F600"},
            {"n", 42},
            {"neg", -7},
            {"r", -1.5},
            {"big", 1e300},
            {"t", true},
            {"f", false},
            {"z", nullptr},
            {"e", txt::list{}},
            {"o", txt::object{}},
            {"xs", txt::list{1, "two", 3.5, txt::list{4}}},
            {"m", txt::object{{"key", "v"}, {"n", 7}, {"in", txt::object{{"deep", "x"}}}}},
            {"cp", 0x1F600},
            {"bad", 0xD800},
            {"loop", self},
        };
        switch (pick % 4) {
            case 0: return rich;
            case 1: return txt::value();
            case 2: return txt::list{rich, "x", 0};
            default: return txt::value("text alone");
        }
    }

    // Whether a render of the source could be long for nothing: many
    // ranges multiply the page, a width of four digits pads it
    bool too_long_to_render(std::string_view source) {
        size_t ranges = 0;
        for (size_t at = source.find("range"); at != std::string_view::npos; at = source.find("range", at + 1)) {
            ++ranges;
        }
        if (ranges > 4) {
            return true;
        }
        size_t digits = 0;
        for (char c : source) {
            digits = c >= '0' && c <= '9' ? digits + 1 : 0;
            if (digits >= 4) {
                return true;
            }
        }
        return false;
    }

    // A value of the program's: records in a vector, a deque, an optional
    // and a sorted map, read through a view whose getter of an item's id
    // may change the record holding them (the act the input picks, at the
    // read it picks)
    struct item {
        int32_t id = 0;
        string s;
    };
    struct rec {
        int32_t n = 0;
        vector<item> xs;
        deque<item> dq;
        optional<item> one;
        sorted_map<string, item> m;
    };

    struct act_t {
        rec* r = nullptr;
        uint8_t kind = 0;   // 0: none
        uint32_t at = 0;    // the getter's call that acts
        uint32_t calls = 0;
    };
    act_t act;

    // reading: the id of the item whose getter acts (kind 5 keeps the
    // map's entry of that item, kind 6 erases it too: the sorted map of
    // items, whose getters are the program's code, is walked with each
    // entry's node held, package 1559, and the entry being read erased
    // ends the walk)
    void act_now(int32_t reading) {
        if (!act.kind || act.calls++ != act.at) {
            return;
        }
        rec& r = *act.r;
        switch (act.kind % 7) {
            case 0:
                for (int i = 0; i < 64; ++i) {
                    r.xs.push_back(item{i, string("grown")});
                }
                break;
            case 1:
                if (!r.xs.empty()) {
                    r.xs.erase(r.xs.begin());
                }
                break;
            case 2:
                r.xs.clear();
                break;
            case 3:
                r.one.reset();
                break;
            case 4:
                for (int i = 0; i < 64; ++i) {
                    r.dq.push_back(item{i, string("grown")});
                }
                break;
            case 5:
                for (auto it = r.m.begin(); it != r.m.end();) {
                    it = it->second.id == reading ? std::next(it) : r.m.erase(it);
                }
                break;
            default:
                r.m.clear();
                break;
        }
        act.kind = 0;
    }

    mapper_view<item> item_view() {
        return mapper_view<item>({
            {"id",
             [](const item& x) {
                 const int32_t v = x.id;
                 act_now(v);
                 return v;
             }},
            {"s", &item::s},
        });
    }

    mapper_view<rec> rec_view() {
        const auto iv = item_view();
        return mapper_view<rec>({{"n", &rec::n}, {"xs", &rec::xs, iv}, {"dq", &rec::dq, iv}, {"one", &rec::one, iv}, {"m", &rec::m, iv}});
    }

    txt::value value_of_item(const item& x) {
        return txt::object{{"id", x.id}, {"s", x.s}};
    }

    // The same data as a value, built by hand: a record a mapping of its
    // entries in the view's order, a container a list, a map a mapping in
    // its order, an empty optional nothing
    txt::value value_of_rec(const rec& r) {
        vector<txt::value> xs;
        for (const item& x : r.xs) {
            xs.push_back(value_of_item(x));
        }
        vector<txt::value> dq;
        for (const item& x : r.dq) {
            dq.push_back(value_of_item(x));
        }
        txt::object m;
        for (const auto& [k, x] : r.m) {
            m.set(k, value_of_item(x));
        }
        return txt::object{{"n", r.n}, {"xs", txt::list(xs)}, {"dq", txt::list(dq)}, {"one", r.one ? value_of_item(*r.one) : txt::value()}, {"m", m}};
    }

    // The record from the source's bytes: as many items as the input picks
    void fill(rec& r, std::string_view source, uint8_t pick) {
        r.n = int32_t(source.size());
        const size_t items = source.empty() ? 0 : uint8_t(source[0]) % 9;
        for (size_t i = 0; i < items; ++i) {
            const std::string_view s = source.substr(std::min(i, source.size()), 3);
            const item x{int32_t(i), string(s)};
            r.xs.push_back(x);
            r.dq.push_back(x);
            r.m[string("k" + std::to_string(i))] = x;
        }
        if (pick & 0x40) {
            r.one = item{99, string("one")};
        }
    }

    void typed_rendering(const txt::stencil& t, std::string_view source, uint8_t pick) {
        const auto view = rec_view();
        rec r;
        fill(r, source, pick);
        act = act_t{};
        string page = t.render(r, view);
        sgcl_fuzz::output(2 * page.size());
        check(t.render(value_of_rec(r)) == page);
        // a getter changing the value: a page or the walk's logic_error
        const uint8_t kind = uint8_t(1 + (source.size() > 1 ? uint8_t(source[1]) : 0) % 7);
        act = act_t{&r, kind, source.size() > 2 ? uint8_t(source[2]) % 24u : 0u, 0};
        try {
            string changed = t.render(r, view);
            sgcl_fuzz::output(changed.size());
        } catch (const std::logic_error& e) {
            check(std::string_view(e.what()).find("changed the value") != std::string_view::npos);
        }
        act = act_t{};
    }

    void rendering(const txt::stencil& t, std::string_view source, const txt::value& data) {
        string page = t.render(data);
        sgcl_fuzz::output(2 * page.size());   // this one and the one compared with it
        check(t.render(data) == page);
        check(t.render_to(slice<char>(), data) == page.size());
        char little[16];
        size_t size = t.render_to(span<char>(little, sizeof little), data);
        check(size == page.size());
        size_t shown = std::min(size, sizeof little);
        check(std::string_view(little, shown) == page.as_string_view().substr(0, shown));
        {
            std::string all;
            {
                sgcl_fuzz::unmetered off;   // the harness's buffer
                all.assign(page.size(), '\0');
            }
            size = t.render_to(span<char>(all.data(), all.size()), data);
            check(size == page.size() && std::string_view(all) == page.as_string_view());
        }
        if (utf8::valid(source)) {
            check(utf8::valid(page.as_string_view()));
        }
        auto bounded = t.render(data, txt::stencil_options{.max_output = page.size(), .max_steps = UINT64_MAX});
        sgcl_fuzz::output(page.size());
        check(bounded.has_value() && *bounded == page);
        auto sized = t.render_to(span<char>(little, sizeof little), data,
                                 txt::stencil_options{.max_output = page.size(), .max_steps = UINT64_MAX});
        check(sized.has_value() && *sized == page.size());
        if (!page.empty()) {
            auto over = t.render(data, txt::stencil_options{.max_output = page.size() - 1, .max_steps = UINT64_MAX});
            check(!over.has_value() && over.error().offset() == 0 && !over.error().message().empty());
        }
        sgcl_fuzz::output(page.size());   // the one a byte too long, refused when it ran out
        auto none = t.render(data, txt::stencil_options{.max_output = SIZE_MAX, .max_steps = 0});
        check(none.has_value() == (t.steps() == 0));
    }
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    if (size < 1 || size > (size_t(1) << 20)) {
        return 0;
    }
    std::string_view source(reinterpret_cast<const char*>(data + 1), size - 1);
    string src(source);
    auto t = txt::detail::StencilParser::parse(src, source, txt::stencil_functions::builtin());
    check(t.has_value() == txt::stencil::parses(src));
    if (!t) {
        const auto& e = t.error();
        check(e.offset() <= source.size());
        check(!e.message().empty());
        size_t line = 1, column = 1;
        for (size_t i = 0; i < e.offset(); ++i) {
            if (source[i] == '\n') {
                ++line;
                column = 1;
            } else {
                ++column;
            }
        }
        check(e.line() == line && e.column() == column);
        return 0;
    }
    check(t->source().as_string_view() == source);
    if (source.find("{{") == std::string_view::npos) {
        check(t->steps() == (source.empty() ? 0u : 1u));
        check(t->render(txt::value()).as_string_view() == source);
    }
    if (too_long_to_render(source)) {
        // only within limits, which stop it: a page or which limit it reached
        auto r = t->render(data_of(data[0]), txt::stencil_options{.max_output = 1 << 16, .max_steps = 1 << 16});
        sgcl_fuzz::output(r.has_value() ? r->size() : size_t(1) << 16);
        check(r.has_value() ? r->size() <= (1u << 16) : !r.error().message().empty());
        return 0;
    }
    if (source.find("template") != std::string_view::npos || source.find("block") != std::string_view::npos) {
        // templates that call one another (DESIGN 614): a template that calls
        // itself twice is 2^24 calls before the plain render ends its page
        // (the default max_steps; about a second, too slow an input for the
        // fuzzer), so the plain one is asked only of a page the small limits
        // let through
        auto probe = t->render(data_of(data[0]), txt::stencil_options{.max_output = 1 << 16, .max_steps = 1 << 16});
        sgcl_fuzz::output(probe.has_value() ? probe->size() : size_t(1) << 16);
        if (!probe) {
            check(!probe.error().message().empty());
            return 0;
        }
    }
    if (data[0] & 0x80) {
        typed_rendering(*t, source, data[0]);
        return 0;
    }
    rendering(*t, source, data_of(data[0]));
    return 0;
}
