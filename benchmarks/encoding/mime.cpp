//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// encoding::mime against Go's mime and http.DetectContentType
// (benchmarks/go/mime), the same work and the same bytes.
//   mime sgcl [op=parse] [count]
//
//   parse       mime::parse("text/html; charset=utf-8") (Go: ParseMediaType)
//   parse_2231  mime::parse of RFC 2231's continuations of three pieces
//   format      to_string of multipart/form-data with a boundary (Go:
//               FormatMediaType of the type and the map)
//   extension   mime::type_by_extension of a file's name (Go:
//               TypeByExtension(filepath.Ext(name)))
//   sniff_html  mime::sniff of 512 bytes of an HTML page
//   sniff_png   mime::sniff of a PNG's header and zeros, 512 bytes
//   sniff_text  mime::sniff of 512 bytes of plain text, read whole
//   data_url    data_url::parse of 1 KB in base64 (no reference: Go's
//               standard library has no data: URL)
//
// Prints nanoseconds per operation.
#include <benchmarks/common.h>
#include <sgcl/encoding/mime.h>

#include <cstdlib>
#include <cstring>
#include <string>

using namespace sgcl;
using encoding::mime;

namespace {
    volatile size_t sink = 0;

    template<class F>
    double timed(long count, F&& f) {
        for (long i = 0; i < std::min(count, 1000L); ++i) {
            f();
        }
        auto t0 = bench::Clock::now();
        for (long i = 0; i < count; ++i) {
            f();
        }
        return bench::seconds_since(t0) / double(count) * 1e9;
    }

    std::string repeat(const std::string& s, size_t n) {
        std::string r;
        for (size_t i = 0; i < n; ++i) {
            r += s;
        }
        return r;
    }
}

int main(int argc, char** argv) {
    const char* variant = argc > 1 ? argv[1] : "sgcl";
    const char* op = argc > 2 ? argv[2] : "parse";
    if (std::strcmp(variant, "sgcl") != 0) {
        std::fprintf(stderr, "usage: mime sgcl [parse|parse_2231|format|extension|sniff_html|sniff_png|sniff_text|data_url] [count]\n");
        return 2;
    }
    long count = argc > 3 ? std::atol(argv[3]) : 2000000L;
    const string type = "text/html; charset=utf-8";
    const string rfc2231 = "application/x-stuff; title*0*=us-ascii'en'This%20is%20even%20more%20; title*1*=%2A%2A%2Afun%2A%2A%2A%20; title*2=\"isn't it!\"";
    const mime form = mime("multipart/form-data").with_param("boundary", "----x0123456789");
    const string file = "photos/IMG_0001.jpg";
    const string html = string(("<!DOCTYPE html>\n<html><head><title>x</title></head><body>" + repeat("<p>text</p>", 40) + "</body></html>").substr(0, 512));
    const string png = string(std::string("\x89PNG\r\n\x1a\n\x00\x00\x00\rIHDR", 16) + std::string(496, '\0'));
    const string text = string(repeat("plain words of a text file, ", 20).substr(0, 512));
    std::string kb;
    for (int i = 0; i < 1024; ++i) {
        kb += char(i * 31 + 7);
    }
    const string url = encoding::data_url(mime("application/octet-stream"), span<const byte>(reinterpret_cast<const byte*>(kb.data()), kb.size())).to_string();
    double ns;
    if (!std::strcmp(op, "parse")) {
        ns = timed(count, [&] {
            auto m = mime::parse(type);
            sink += m->type().size() + m->param("charset")->size();
        });
    } else if (!std::strcmp(op, "parse_2231")) {
        ns = timed(count, [&] {
            auto m = mime::parse(rfc2231);
            sink += m->type().size() + m->param("title")->size();
        });
    } else if (!std::strcmp(op, "format")) {
        ns = timed(count, [&] { sink += form.to_string().size(); });
    } else if (!std::strcmp(op, "extension")) {
        ns = timed(count, [&] { sink += mime::type_by_extension(file).size(); });
    } else if (!std::strcmp(op, "sniff_html")) {
        ns = timed(count, [&] { sink += mime::sniff(html).size(); });
    } else if (!std::strcmp(op, "sniff_png")) {
        ns = timed(count, [&] { sink += mime::sniff(png).size(); });
    } else if (!std::strcmp(op, "sniff_text")) {
        ns = timed(count, [&] { sink += mime::sniff(text).size(); });
    } else if (!std::strcmp(op, "data_url")) {
        ns = timed(count, [&] { sink += encoding::data_url::parse(url)->bytes().size(); });
    } else {
        std::fprintf(stderr, "mime: no op called %s\n", op);
        return 2;
    }
    std::printf("%s op=%s count=%ld ns/op=%.1f\n", variant, op, count, ns);
}
