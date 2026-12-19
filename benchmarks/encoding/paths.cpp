//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// XPath and JSONPath, compiled and run: typical expressions over a typical
// document, for the A/B of a change to their compilers or their runs (no
// reference: Go's standard library has neither).
//   paths sgcl [op=xpath] [items=200] [seconds=2]
//
//   xpath          each of 14 expressions compiled and its nodes or value
//                  taken over a catalog of `items` books
//   xpathcompile   the expressions compiled alone
//   xpatheval      their nodes or values over the catalog, compiled once
//   jsonpath       each of 16 queries compiled and selected over a store
//                  of `items` books (RFC 9535's bookstore, larger)
//   jsonpathcompile, jsonpatheval  as for XPath
//
// Prints nanoseconds per round (all the expressions once).
#include <benchmarks/common.h>
#include <sgcl/core.h>
#include <sgcl/encoding.h>

#include <cstdlib>
#include <cstring>
#include <string>

using namespace sgcl;
using encoding::json;
using encoding::json_path;
using encoding::xml;
using encoding::xpath;

namespace {
    volatile size_t sink;

    std::string catalog(int books) {
        std::string d = "<catalog>";
        for (int i = 0; i < books; ++i) {
            auto n = std::to_string(i);
            d += "<book id=\"b" + n + "\" lang=\"" + (i % 3 ? "pl" : "en") + "\" available=\"" + (i % 7 ? "true" : "false") + "\">";
            d += "<title>Title number " + n + "</title>";
            d += "<author first=\"Jan\" last=\"" + (i % 5 ? std::string("Nowak") : std::string("Kowalski")) + "\"/>";
            d += "<price>" + std::to_string(10 + i % 90) + ".99</price>";
            d += "<description>  A book about things,   number " + n + ".  </description>";
            d += "</book>";
        }
        return d + "</catalog>";
    }

    const char* const XPaths[] = {
        "/catalog/book[@id='b42']/title",
        "//book[price > 50]/@id",
        "count(//book[author/@last = 'Kowalski'])",
        "sum(//book/price)",
        "//book[position() <= 3]/title",
        "//book[last()]/title",
        "string(//book[@id='b199']/title)",
        "//book[contains(title, '17')]",
        "//book[price > 20 and price < 30 or @lang = 'en']",
        "/catalog/book[3]/following-sibling::book[1]/@id",
        "//title[starts-with(., 'Title number 1')]",
        "normalize-space(//book[1]/description)",
        "//book[not(@available = 'false')][price mod 2 = 1]/title",
        "boolean(//book[@id='b10'] | //book[@id='b20'])",
    };

    std::string store(int books) {
        std::string d = "{\"store\": {\"book\": [";
        for (int i = 0; i < books; ++i) {
            auto n = std::to_string(i);
            d += i ? ", " : "";
            d += "{\"category\": \"" + std::string(i % 4 ? "fiction" : "reference") + "\", \"author\": \"Author " + n + "\", \"title\": \"Title number " + n
                + "\", \"price\": " + std::to_string(5 + i % 40) + ".99";
            if (i % 3 == 0) {
                d += ", \"isbn\": \"0-553-" + n + "\"";
            }
            d += "}";
        }
        return d + "], \"bicycle\": {\"color\": \"red\", \"price\": 19.99}}}";
    }

    const char* const JsonPaths[] = {
        "$.store.book[*].author",
        "$..author",
        "$.store.*",
        "$.store..price",
        "$..book[2]",
        "$..book[-1]",
        "$..book[0,1]",
        "$..book[:2]",
        "$..book[?@.isbn]",
        "$..book[?@.price<10]",
        "$..*",
        "$.store.book[?@.price > 20 && @.price < 30 || @.category == 'reference'].title",
        "$.store.book[?match(@.author, 'Author 1.*')]",
        "$.store.book[?length(@.title) > 15 && count(@.*) == 5]",
        "$.store.book[?search(@.title, 'number 7')].price",
        "$..book[?@.price == $.store.bicycle.price]",
    };

    template<class F>
    double timed(double seconds, long& count, F&& f) {
        f();   // warm up
        long n = 0;
        auto t0 = bench::Clock::now();
        double elapsed = 0;
        do {
            for (int k = 0; k < 16; ++k) {
                f();
            }
            n += 16;
            elapsed = bench::seconds_since(t0);
        } while (elapsed < seconds);
        count = n;
        return elapsed * 1e9 / double(n);
    }
}

int main(int argc, char** argv) {
    const char* variant = argc > 1 ? argv[1] : "sgcl";
    if (!bench::has_variant(variant, {"sgcl"})) {
        std::fprintf(stderr, "usage: paths sgcl [xpath|xpathcompile|xpatheval|jsonpath|jsonpathcompile|jsonpatheval] [items] [seconds]\n");
        return 2;
    }
    const char* op = argc > 2 ? argv[2] : "xpath";
    if (!bench::has_variant(op, {"xpath", "xpathcompile", "xpatheval", "jsonpath", "jsonpathcompile", "jsonpatheval"})) {
        std::fprintf(stderr, "paths: no op called %s\n", op);
        return 2;
    }
    const int items = argc > 3 ? std::atoi(argv[3]) : 200;
    const double seconds = argc > 4 ? std::atof(argv[4]) : 2.0;
    long count = 0;
    double ns = 0;
    if (!std::strncmp(op, "xpath", 5)) {
        const xml tree = xml::parse(string(catalog(items))).value();
        vector<string> texts;
        for (const char* e : XPaths) {
            texts.push_back(string(e));
        }
        auto run = [&](const xpath& x) {
            if (x.type() == xpath::result_type::node_set) {
                sink += x.nodes(tree).size();
            } else {
                sink += x.string_of(tree).size();
            }
        };
        if (!std::strcmp(op, "xpath")) {
            ns = timed(seconds, count, [&] {
                for (const string& e : texts) {
                    run(xpath::parse(e).value());
                }
            });
        } else if (!std::strcmp(op, "xpathcompile")) {
            ns = timed(seconds, count, [&] {
                for (const string& e : texts) {
                    sink += xpath::parse(e)->to_string().size();
                }
            });
        } else {
            vector<xpath> compiled;
            for (const string& e : texts) {
                compiled.push_back(xpath::parse(e).value());
            }
            ns = timed(seconds, count, [&] {
                for (const xpath& x : compiled) {
                    run(x);
                }
            });
        }
    } else {
        const json doc = json::parse(string(store(items))).value();
        vector<string> texts;
        for (const char* q : JsonPaths) {
            texts.push_back(string(q));
        }
        if (!std::strcmp(op, "jsonpath")) {
            ns = timed(seconds, count, [&] {
                for (const string& q : texts) {
                    sink += json_path::parse(q)->select(doc).size();
                }
            });
        } else if (!std::strcmp(op, "jsonpathcompile")) {
            ns = timed(seconds, count, [&] {
                for (const string& q : texts) {
                    sink += json_path::parse(q)->singular();
                }
            });
        } else {
            vector<json_path> compiled;
            for (const string& q : texts) {
                compiled.push_back(json_path::parse(q).value());
            }
            ns = timed(seconds, count, [&] {
                for (const json_path& q : compiled) {
                    sink += q.select(doc).size();
                }
            });
        }
    }
    std::printf("paths sgcl %s items=%d: %.0f ns/round (%ld rounds)\n", op, items, ns, count);
    return 0;
}
