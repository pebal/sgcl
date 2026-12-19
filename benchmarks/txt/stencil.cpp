//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// What it costs to write a page from a shape read beforehand.
//   stencil <sgcl|twopass|parse> [op=simple] [count]
//
// The `sgcl` variant renders a template read once outside the loop,
// which is the way a template is used: read at startup, written per
// request. The `parse` variant reads the same source inside the loop
// instead and renders nothing, so the two columns of a row say what the
// reading cost and what the writing costs, and whether reading once was
// worth the trouble of a compiled form at all.
//
// The `twopass` variant is the road render() took before its room could
// grow: the page written once into a buffer on the stack to be measured
// and, when it did not fit, written over again into one sized from that.
// It is spelled out here with render_to, which still has exactly that
// contract, so that the two roads can be told apart in one binary on one
// machine rather than by building the library twice. The rows where they
// differ at all are page1k, page10k and page100k; `rows` fits the stack
// room and takes the same road either way.
//
// Which is also the one thing this variant cannot be asked. Both roads
// go through the same walk and pay the same for asking after each step
// whether it fitted, so a page that fits reads the same on both and
// says nothing about what the asking costs. That question is only
// answerable against a binary built from the commit before the room
// could grow, the two alternated in one window; asked here instead, it
// answered "no difference" while the short page was paying fourteen per
// cent. What a row of this table means is the second walk and nothing
// else.
//
//   empty     a page with no action in it, forty-five characters: what
//             a step costs when there is only one
//   simple    one value in a line of text
//   five      five values, which is more than a format pattern keeps
//             steps for
//   spec      one value with a specification after the colon,
//             {{ n:>8.2f }} — the road through format.h's writers
//   branch    an if with an else over a truth
//   rows      a walk over ten rows of two fields each, an if inside it:
//             the shape of an actual page
//   rows100   the same over a hundred rows, where the page no longer
//             fits the room render keeps on the stack
//   page1k    the same walk over as many rows as come to a page of about
//             a kilobyte, which is where the stack room is first left
//             behind
//   page10k   ten kilobytes of it
//   page100k  a hundred: the size of a page somebody actually serves,
//             and where walking the whole of it a second time is the
//             thing worth not doing
//   pipe      one value through two functions of the pipeline
//   deep      a path four names long
//   miss      a name the data does not carry, which walks the mapping
//             and finds nothing
//   to        rows, written into a buffer the caller lends: no string is
//             handed back and nothing is allocated
//   tree      a template that calls itself over a binary tree of seven
//             levels, 127 calls a page: the road of the calls
//             (stencil_run_calls and the call op) at its deepest
//   calls     a define called once a row in a walk over 200 rows: the
//             same road, shallow, a call per row
//   typed     a value of the program's (a described type of four plain
//             fields) through its view: the walk over a typed value
//   typed_ints  a described type holding ten numbers in a vector: a
//             container whose elements run none of the program's code
//   typed_rows  rows, the rows a vector of ten described records: the
//             walk by index, each record noted while it is read
//   typed_map  the same ten records in a sorted map under their names
//   typed_map_nested  ten records of a name and a vector of four numbers
//             in a sorted map under their names: values whose walk is not
//             flat, each entry's node held (package 1559)
//   typed_map_nested1k  the same of a thousand records a page
//   typed_getter  typed_rows with the vector read by a getter returning
//             a reference to it: the walk copies it once and walks the
//             copy (DESIGN 1522)
//   typed_recgetter  typed's record read by a getter returning a reference
//             to it: the walk copies the record once a render and walks
//             the copy (DESIGN 1522); typed is its floor
//
// Every op runs over a stream of different values and not one repeated,
// because half of what writing a number costs is that its length cannot
// be predicted, and a repeated value hides exactly that.
//
// What to read it against. There is no second implementation to compare
// with here: Go's text/template is the oracle the tests use and it is
// another language, and the standard has nothing of the kind. So the
// row that matters is `simple` against what txt::format costs for the
// same line — the template's overhead over writing the same text with
// the pattern known at compile time — and that number is printed beside
// it by the `format` benchmark. Prints nanoseconds per call.
#include <benchmarks/common.h>
#include <sgcl/core.h>
#include <sgcl/core/field_list.h>
#include <sgcl/core/mapper.h>
#include <sgcl/core/sorted_map.h>
#include <sgcl/core/vector.h>
#include <sgcl/txt.h>
#include <sgcl/txt/stencil.h>

#include <cstdint>
#include <cstring>
#include <random>
#include <string>
#include <vector>

namespace {
    const long Values = 1024;

    long count_for(const char* op, long given) {
        if (given) {
            return given;
        }
        if (!std::strcmp(op, "page100k")) {
            return 5'000;
        }
        if (!std::strcmp(op, "page10k")) {
            return 50'000;
        }
        if (!std::strcmp(op, "page1k")) {
            return 300'000;
        }
        if (!std::strcmp(op, "rows100")) {
            return 20'000;
        }
        if (!std::strcmp(op, "rows") || !std::strcmp(op, "to")) {
            return 200'000;
        }
        if (!std::strcmp(op, "pipe")) {
            return 500'000;
        }
        if (!std::strcmp(op, "tree") || !std::strcmp(op, "calls")) {
            return 30'000;
        }
        if (!std::strcmp(op, "typed_rows") || !std::strcmp(op, "typed_map") || !std::strcmp(op, "typed_getter")) {
            return 200'000;
        }
        if (!std::strcmp(op, "typed_map_nested")) {
            return 100'000;
        }
        if (!std::strcmp(op, "typed_map_nested1k")) {
            return 1'000;
        }
        if (!std::strcmp(op, "typed") || !std::strcmp(op, "typed_ints") || !std::strcmp(op, "typed_recgetter")) {
            return 500'000;
        }
        return 2'000'000;
    }

    // How many rows an op walks. The three page sizes are counted from
    // what a row comes to — "<li>user123456: off</li>" is twenty-four
    // characters and the list's own tags are nine — so the names mean
    // what they say; what the page came to is printed beside the number
    // rather than trusted.
    long rows_for(const char* op) {
        if (!std::strcmp(op, "page100k")) {
            return 4200;
        }
        if (!std::strcmp(op, "page10k")) {
            return 420;
        }
        if (!std::strcmp(op, "page1k")) {
            // Forty-two rows come to 996 characters, which still fits
            // the kilobyte on the stack and would have measured nothing:
            // this is meant to be the smallest page that leaves it
            return 48;
        }
        if (!std::strcmp(op, "rows100")) {
            return 100;
        }
        if (!std::strcmp(op, "calls")) {
            return 200;
        }
        return 10;
    }

    // How many pages of data to make beforehand. A thousand of them is
    // what keeps the length of a number from being guessed twice running
    // and is what the small ops use; a hundred thousand characters of
    // rows is another matter, and eight of those are still eight
    // different pages with a different number in every row of them. A
    // power of two, because the walk picks one with a mask.
    long values_for(const char* op) {
        if (!std::strcmp(op, "page100k")) {
            return 8;
        }
        if (!std::strcmp(op, "page10k")) {
            return 32;
        }
        if (!std::strcmp(op, "page1k")) {
            return 256;
        }
        if (!std::strcmp(op, "tree")) {
            return 64;   // 127 nodes each: 64 trees, 8 128 objects
        }
        return Values;
    }

    bool walks_rows(const char* op) {
        return !std::strcmp(op, "rows") || !std::strcmp(op, "rows100")
            || !std::strcmp(op, "to") || !std::strcmp(op, "page1k")
            || !std::strcmp(op, "page10k") || !std::strcmp(op, "page100k")
            || !std::strcmp(op, "calls");
    }

    const char* source_for(const char* op) {
        if (!std::strcmp(op, "empty")) {
            return "nothing happens here and it takes forty-five ch";
        }
        if (!std::strcmp(op, "simple")) {
            return "{{ n }} left";
        }
        if (!std::strcmp(op, "five")) {
            return "{{ a }} {{ b }} {{ c }} {{ d }} {{ e }}";
        }
        if (!std::strcmp(op, "spec")) {
            return "{{ d:>8.2f }}";
        }
        if (!std::strcmp(op, "branch")) {
            return "{{ if on }}yes{{ else }}no{{ end }}";
        }
        if (!std::strcmp(op, "pipe")) {
            return "{{ name | upper | trim }}";
        }
        if (!std::strcmp(op, "deep")) {
            return "{{ a.b.c.d }}";
        }
        if (!std::strcmp(op, "miss")) {
            return "{{ nosuchname }}";
        }
        if (!std::strcmp(op, "tree")) {
            return "{{ define \"node\" }}<li>{{ n }}{{ range kids }}{{ template \"node\" . }}"
                   "{{ end }}</li>{{ end }}<ul>{{ template \"node\" . }}</ul>";
        }
        if (!std::strcmp(op, "calls")) {
            return "{{ define \"item\" }}<li>{{ who }}: {{ if on }}on{{ else }}off{{ end }}</li>{{ end }}"
                   "<ul>{{ range rows }}{{ template \"item\" . }}{{ end }}</ul>";
        }
        if (!std::strcmp(op, "typed")) {
            return "{{ id }} {{ name }} {{ score }} {{ on }}";
        }
        if (!std::strcmp(op, "typed_recgetter")) {
            return "{{ f.id }} {{ f.name }} {{ f.score }} {{ f.on }}";
        }
        if (!std::strcmp(op, "typed_ints")) {
            return "{{ range nums }}{{ . }},{{ end }}";
        }
        if (!std::strcmp(op, "typed_map")) {
            return "<ul>{{ range rows }}<li>{{ .key }}</li>{{ end }}</ul>";
        }
        if (!std::strcmp(op, "typed_map_nested") || !std::strcmp(op, "typed_map_nested1k")) {
            return "<ul>{{ range rows }}<li>{{ .key }}:{{ range .value.nums }} {{ . }}{{ end }}</li>{{ end }}</ul>";
        }
        // rows, rows100, the three page sizes and to
        return "<ul>{{ range rows }}<li>{{ who }}: "
               "{{ if on }}on{{ else }}off{{ end }}</li>{{ end }}</ul>";
    }

    // The values a stream of pages is written from. A thousand of each,
    // so that no number's length is guessed twice running and the whole
    // stays in the first level of cache.
    // A node of the tree op: its number and two children, seven levels
    sgcl::txt::value tree_node(int n, int level) {
        using namespace sgcl;
        txt::list kids;
        if (level < 6) {
            kids = txt::list{tree_node(2 * n + 1, level + 1), tree_node(2 * n + 2, level + 1)};
        }
        return txt::object{{"n", n}, {"kids", kids}};
    }

    struct Stream {
        // The library's vector and not the standard's: a value holds
        // tracked pointers, and those must live on the stack or inside a
        // managed object — the buffer of a std::vector is neither, and
        // what the collector cannot see it collects
        sgcl::vector<sgcl::txt::value> data;
        long count = 0;

        Stream(const char* op, long rows, long values)
        : count(values) {
            using namespace sgcl;
            std::mt19937_64 rng(1);
            for (long i = 0; i < values; ++i) {
                int n = int(rng() % 1000000);
                double d = double(rng() % 100000) + 0.5;
                if (walks_rows(op)) {
                    vector<txt::value> made;
                    for (long r = 0; r < rows; ++r) {
                        made.push_back(txt::object{
                            {"who", txt::format("user{}", n + int(r))},
                            {"on", ((n + r) & 1) != 0},
                        });
                    }
                    data.push_back(txt::object{{"rows", txt::list(made)}});
                } else if (!std::strcmp(op, "tree")) {
                    data.push_back(tree_node(n, 0));
                } else if (!std::strcmp(op, "deep")) {
                    data.push_back(txt::object{{"a", txt::object{{"b", txt::object{
                        {"c", txt::object{{"d", n}}}}}}}});
                } else {
                    data.push_back(txt::object{
                        {"n", n},
                        {"d", d},
                        {"on", (n & 1) != 0},
                        {"name", "  ada lovelace  "},
                        {"a", n}, {"b", n + 1}, {"c", n + 2}, {"e", n + 3},
                    });
                }
            }
        }
    };

    // The first case in a process reads about twice high, so the road is
    // walked before it is timed
    // Never more rounds than are timed: twenty thousand pages of a
    // hundred kilobytes are six seconds of warming for one and a half of
    // measuring, and a page that big is warm long before then.
    template<class F>
    void warm(long count, F&& f) {
        long n = count < 20000 ? count : 20000;
        for (long i = 0; i < n; ++i) {
            f(i);
        }
    }

    template<class F>
    double timed(long count, F&& f) {
        warm(count, f);
        auto t0 = bench::Clock::now();
        for (long i = 0; i < count; ++i) {
            f(i);
        }
        return bench::seconds_since(t0) / double(count) * 1e9;
    }

    volatile size_t sink = 0;

    // What a page came to, printed beside the number so that page10k is
    // seen to be ten kilobytes and not taken on trust
    size_t page = 0;

    double run_render(const char* op, long count) {
        using namespace sgcl;
        Stream in(op, rows_for(op), values_for(op));
        auto t = txt::stencil::parse(string(source_for(op)));
        if (!t) {
            return -1;
        }
        long mask = in.count - 1;
        auto at = [&](long i) { return size_t(i) & mask; };
        page = t->render(in.data[0]).size();
        if (!std::strcmp(op, "to")) {
            char room[8192];
            auto buffer = span<char>(room, room + sizeof room);
            return timed(count, [&](long i) {
                sink += t->render_to(buffer, in.data[at(i)]);
            });
        }
        return timed(count, [&](long i) {
            sink += t->render(in.data[at(i)]).size();
        });
    }

    // The typed ops' values: described types of the program's, each made
    // into the template's data by the walk over its view at every render
    struct Flat {
        int64_t id = 0;
        sgcl::string name;
        double score = 0;
        bool on = false;
        void describe(sgcl::field_list& f) {
            f.add("id", id);
            f.add("name", name);
            f.add("score", score);
            f.add("on", on);
        }
    };
    struct Row {
        sgcl::string who;
        bool on = false;
        void describe(sgcl::field_list& f) {
            f.add("who", who);
            f.add("on", on);
        }
    };
    struct Ints {
        sgcl::vector<int64_t> nums;
        void describe(sgcl::field_list& f) {
            f.add("nums", nums);
        }
    };
    struct Rows {
        sgcl::vector<Row> rows;
        void describe(sgcl::field_list& f) {
            f.add("rows", rows);
        }
    };
    struct RowsGet {
        sgcl::vector<Row> rows;
    };
    struct FlatGet {
        Flat f;
    };
    struct RowMap {
        sgcl::sorted_map<sgcl::string, Row> rows;
        void describe(sgcl::field_list& f) {
            f.add("rows", rows);
        }
    };
    struct NestedRow {
        sgcl::string who;
        sgcl::vector<int64_t> nums;
        void describe(sgcl::field_list& f) {
            f.add("who", who);
            f.add("nums", nums);
        }
    };
    struct NestedMap {
        sgcl::sorted_map<sgcl::string, NestedRow> rows;
        void describe(sgcl::field_list& f) {
            f.add("rows", rows);
        }
    };

    template<class T, class Make>
    double run_typed_of(const char* op, long count, Make&& make, const sgcl::mapper_view<T>& view) {
        using namespace sgcl;
        vector<T> in;
        std::mt19937_64 rng(1);
        for (long i = 0; i < Values; ++i) {
            in.push_back(make(int(rng() % 1000000)));
        }
        auto t = txt::stencil::parse(string(source_for(op)));
        if (!t) {
            return -1;
        }
        auto at = [&](long i) { return size_t(i) & size_t(Values - 1); };
        page = t->render(in[0], view).size();
        return timed(count, [&](long i) {
            sink += t->render(in[at(i)], view).size();
        });
    }

    // The same through the type's default view, made here as before
    template<class T, class Make>
    double run_typed_of(const char* op, long count, Make&& make) {
        const sgcl::mapper_view<T> view;
        return run_typed_of<T>(op, count, make, view);
    }

    Flat flat_of(int n) {
        Flat f;
        f.id = n;
        f.name = sgcl::txt::format("user{}", n);
        f.score = double(n % 1000) + 0.5;
        f.on = (n & 1) != 0;
        return f;
    }

    double run_typed(const char* op, long count) {
        using namespace sgcl;
        if (!std::strcmp(op, "typed")) {
            return run_typed_of<Flat>(op, count, [](int n) { return flat_of(n); });
        }
        if (!std::strcmp(op, "typed_recgetter")) {
            const mapper_view<FlatGet> view({{"f", [](const FlatGet& x) -> const Flat& { return x.f; }}});
            return run_typed_of<FlatGet>(op, count, [](int n) { return FlatGet{flat_of(n)}; }, view);
        }
        if (!std::strcmp(op, "typed_ints")) {
            return run_typed_of<Ints>(op, count, [](int n) {
                Ints x;
                for (int r = 0; r < 10; ++r) {
                    x.nums.push_back(int64_t(n) * 7 + r);
                }
                return x;
            });
        }
        if (!std::strcmp(op, "typed_rows")) {
            return run_typed_of<Rows>(op, count, [](int n) {
                Rows x;
                for (int r = 0; r < 10; ++r) {
                    x.rows.push_back(Row{txt::format("user{}", n + r), ((n + r) & 1) != 0});
                }
                return x;
            });
        }
        if (!std::strcmp(op, "typed_getter")) {
            const mapper_view<RowsGet> view({{"rows", [](const RowsGet& x) -> const vector<Row>& { return x.rows; }}});
            return run_typed_of<RowsGet>(op, count, [](int n) {
                RowsGet x;
                for (int r = 0; r < 10; ++r) {
                    x.rows.push_back(Row{txt::format("user{}", n + r), ((n + r) & 1) != 0});
                }
                return x;
            }, view);
        }
        if (!std::strcmp(op, "typed_map_nested") || !std::strcmp(op, "typed_map_nested1k")) {
            const int entries = !std::strcmp(op, "typed_map_nested") ? 10 : 1000;
            return run_typed_of<NestedMap>(op, count, [entries](int n) {
                NestedMap x;
                for (int r = 0; r < entries; ++r) {
                    NestedRow row;
                    row.who = txt::format("user{}", n + r);
                    for (int k = 0; k < 4; ++k) {
                        row.nums.push_back(int64_t(n + r) * 4 + k);
                    }
                    x.rows[txt::format("user{}", n + r)] = row;
                }
                return x;
            });
        }
        return run_typed_of<RowMap>(op, count, [](int n) {
            RowMap x;
            for (int r = 0; r < 10; ++r) {
                x.rows[txt::format("user{}", n + r)] = Row{txt::format("user{}", n + r), ((n + r) & 1) != 0};
            }
            return x;
        });
    }

    bool typed(const char* op) {
        return !std::strncmp(op, "typed", 5);
    }

    // The road render() took before its room could grow, written out in
    // terms of render_to, which still keeps that contract: the page
    // measured into a buffer on the stack, and written over again into
    // one sized from it when it did not fit. The same string is handed
    // back at the end of both, so what is being compared is the walk and
    // the room and nothing else.
    double run_twopass(const char* op, long count) {
        using namespace sgcl;
        Stream in(op, rows_for(op), values_for(op));
        auto t = txt::stencil::parse(string(source_for(op)));
        if (!t) {
            return -1;
        }
        long mask = in.count - 1;
        auto at = [&](long i) { return size_t(i) & mask; };
        page = t->render(in.data[0]).size();
        return timed(count, [&](long i) {
            char room[1024];
            const auto& data = in.data[at(i)];
            size_t n = t->render_to(span<char>(room, room + sizeof room), data);
            if (n <= sizeof room) {
                sink += string(room, n).size();
                return;
            }
            // A std::string and not the library's: this is the buffer
            // the old road sized, and it holds characters and no pointer
            // the collector has to find
            std::string wider(n, '\0');
            t->render_to(span<char>(wider.data(), wider.data() + n), data);
            sink += string(wider.data(), n).size();
        });
    }

    // The same source read over and over and nothing rendered: what the
    // compiled form saves every time a page is written
    double run_parse(const char* op, long count) {
        using namespace sgcl;
        string source(source_for(op));
        return timed(count, [&](long) {
            auto t = txt::stencil::parse(source);
            sink += t ? t->steps() : 0;
        });
    }
}

int main(int argc, char** argv) {
    const char* variant = argc > 1 ? argv[1] : "sgcl";
    if (!bench::has_variant(variant, {"sgcl", "twopass", "parse"})) {
        std::fprintf(stderr, "usage: stencil <sgcl|twopass|parse> [empty|simple|five|spec|"
                             "branch|rows|rows100|page1k|page10k|page100k|pipe|deep|miss|to|tree|calls|"
                             "typed|typed_ints|typed_rows|typed_map|typed_map_nested|typed_map_nested1k|typed_getter|typed_recgetter] "
                             "[count]\n");
        return 2;
    }
    const char* op = argc > 2 ? argv[2] : "simple";
    // An op nobody wrote would otherwise fall through every comparison
    // and print a nought, which in a table reads as a measurement
    if (!bench::has_variant(op, {"empty", "simple", "five", "spec", "branch", "rows",
                                 "rows100", "page1k", "page10k", "page100k", "pipe",
                                 "deep", "miss", "to", "tree", "calls", "typed", "typed_ints",
                                 "typed_rows", "typed_map", "typed_map_nested", "typed_map_nested1k", "typed_getter", "typed_recgetter"})) {
        std::fprintf(stderr, "stencil: no op called %s\n", op);
        return 2;
    }
    long count = count_for(op, argc > 3 ? std::atol(argv[3]) : 0);
    if (typed(op) && std::strcmp(variant, "sgcl")) {
        std::fprintf(stderr, "stencil: the typed ops are of the sgcl variant only\n");
        return 2;
    }
    double ns = !std::strcmp(variant, "parse") ? run_parse(op, count)
              : !std::strcmp(variant, "twopass") ? run_twopass(op, count)
              : typed(op) ? run_typed(op, count)
              : run_render(op, count);
    if (ns < 0) {
        std::printf("%s op=%s count=%ld ns/op=n/a\n", variant, op, count);
        return 0;
    }
    std::printf("%s op=%s count=%ld page=%zu ns/op=%.2f\n", variant, op, count, page, ns);
    return 0;
}
