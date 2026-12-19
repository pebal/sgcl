//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// http::assets and its lexer of module specifiers: fingerprints and SRI
// against Python's hashlib (the values printed by it, below), the import
// map (compared after parsing), the preload order, the variants decoded by
// brotli, zstd and gzip run as programs, build -> from_manifest equal to
// load, the template functions, the handler's caching; the lexer on
// hand-written modules (strings and comments holding "import", regular
// expressions with quotes, nested template literals, export * from).
#include <tests/types.h>
#include <tests/net/capped_starts.h>
#include <tests/common/temp_dir.h>
#include <tests/common/memory_meter.h>
#include <sgcl/net/http/http.h>
#include <sgcl/net/http/assets.h>
#include <sgcl/net/http/html.h>
#include <sgcl/io/virtual_fs.h>
#include <sgcl/txt/stencil.h>
// the library's own (DESIGN 571 point 2: src/, never installed)
#include <src/net/http/detail/js_imports.h>

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

using namespace sgcl;

namespace {
    namespace http = sgcl::net::http;
    namespace fsys = std::filesystem;

    std::string text(const sgcl::string& s) {
        return std::string(s.as_string_view());
    }

    void put(const io::fs& t, const char* name, const std::string& data) {
        std::string_view n(name);
        if (auto slash = n.rfind('/'); slash != std::string_view::npos) {
            ASSERT_TRUE(t.mkdir_all(sgcl::string(n.substr(0, slash))));
        }
        ASSERT_TRUE(t.write_file(name, sgcl::string(data)));   // the file keeps its bytes: a string holds them
    }

    // The tree of the test and what Python printed for its files:
    //   python3 -c 'import hashlib,base64; b=open(f,"rb").read(); print(hashlib.sha256(b).hexdigest()[:12],
    //                "sha384-"+base64.b64encode(hashlib.sha384(b).digest()).decode())'
    const char* AppJs = "import { a } from \"./lib/a.js\";\nimport \"./lib/b.js\";\nconsole.log(a);\n";
    const char* AJs = "export * from \"./c.js\";\nexport const a = 1;\n";
    const char* BJs = "import c from './c.js';\nconst lazy = () => import(\"./lazy.js\");\n";
    const char* CJs = "export default 3;\n";
    const char* LazyJs = "export const z = 0;\n";
    const char* Css = "body { color: red; }\n";

    io::fs site() {
        auto t = io::memory_fs();
        put(t, "app.js", AppJs);
        put(t, "lib/a.js", AJs);
        put(t, "lib/b.js", BJs);
        put(t, "lib/c.js", CJs);
        put(t, "lib/lazy.js", LazyJs);
        put(t, "style.css", Css);
        return t;
    }

    std::vector<std::string> specifiers(const std::string& src) {
        std::vector<std::string> out;
        for (auto& s : http::detail::js_imports(src).specifiers) {
            out.push_back((s.dynamic ? "dyn:" : "") + src.substr(s.at, s.size));
        }
        return out;
    }

    struct Got {
        int status;
        std::string body, encoding, cache, etag, type, vary;
    };

    Got get(const http::handler& h, const char* target, std::initializer_list<std::pair<const char*, const char*>> fields = {}) {
        http::server s;
        s.route("/", h);
        auto r = http::test_request("GET", target);
        for (auto& f : fields) {
            r.headers().add(f.first, f.second);
        }
        http::response_recorder rec;
        rec.serve(s, r);
        return {rec.status(), text(rec.body()), text(rec.header("Content-Encoding")), text(rec.header("Cache-Control")), text(rec.header("ETag")),
                text(rec.header("Content-Type")), text(rec.header("Vary"))};
    }
}

TEST(HttpJsImports_Tests, StaticDynamicAndReexports) {
    EXPECT_EQ(specifiers("import \"a\"; import b from 'b'; import * as c from \"c\"; import {d, e as f} from \"d\";"),
              (std::vector<std::string>{"a", "b", "c", "d"}));
    EXPECT_EQ(specifiers("export * from \"x\"; export * as ns from 'y'; export { a, b as c } from \"z\"; export { q }; export const r = 1;"),
              (std::vector<std::string>{"x", "y", "z"}));
    EXPECT_EQ(specifiers("const m = await import('./m.js'); import(variable); import(`./t.js`);"), (std::vector<std::string>{"dyn:./m.js"}));
    // multi-line clauses, attributes
    EXPECT_EQ(specifiers("import {\n  a,\n  b,\n} from\n  \"./ab.js\" with { type: \"json\" };"), (std::vector<std::string>{"./ab.js"}));
    // import.meta and members named import are none
    EXPECT_EQ(specifiers("const u = import.meta.url; obj.import(\"x\"); a?.import(\"y\");"), (std::vector<std::string>{}));
    // an export list without from, followed by an import: both read right
    EXPECT_EQ(specifiers("export { a }\nimport \"after\";"), (std::vector<std::string>{"after"}));
}

TEST(HttpJsImports_Tests, WhatHidesTheWord) {
    // strings, comments, template literals with nested ${}
    EXPECT_EQ(specifiers("const s = \"import x from 'no'\"; // import 'no2'\n/* import \"no3\" */ import 'yes';"), (std::vector<std::string>{"yes"}));
    EXPECT_EQ(specifiers("const t = `a ${ `b ${ { k: \"import 'no'\" }.k } import 'no2'` } c`; import 'yes';"), (std::vector<std::string>{"yes"}));
    EXPECT_EQ(specifiers("const t = `${ import('dyn.js') }`;"), (std::vector<std::string>{"dyn:dyn.js"}));
    // regular expressions with quotes and slashes: after ( = , return
    EXPECT_EQ(specifiers("const r = /['\"]import 'no'/g; if (/a\\/b[/']/.test(x)) {} import 'yes';"), (std::vector<std::string>{"yes"}));
    EXPECT_EQ(specifiers("function f() { return /'/; } import 'yes';"), (std::vector<std::string>{"yes"}));
    // a division is no regular expression: the quote after it is a string's
    EXPECT_EQ(specifiers("const q = a / 2 / b; const s = 'x'; import 'yes';"), (std::vector<std::string>{"yes"}));
    EXPECT_EQ(specifiers("const q = (a) / b / 'c'; import 'yes';"), (std::vector<std::string>{"yes"}));
    // a specifier with an escape is left out (a misread costs a hint)
    EXPECT_EQ(specifiers("import '\\x61.js'; import 'b.js';"), (std::vector<std::string>{"b.js"}));
}

TEST(HttpJsImports_Tests, Bounds) {
    // unterminated forms end the lexing without a fault
    for (const char* bad : {"import '", "`${", "/* import 'x'", "const r = /abc", "import {a", "export {", "`${`${`${", "\\", "'\\"}) {
        auto r = http::detail::js_imports(bad);
        EXPECT_LE(r.specifiers.size(), 1u) << bad;
    }
    // nesting past the bound: truncated
    std::string deep;
    for (size_t i = 0; i < http::detail::JsImportsMaxNesting + 1; ++i) {
        deep += "`${";
    }
    EXPECT_TRUE(http::detail::js_imports(deep).truncated);
    // specifiers past the bound: truncated at it
    std::string many;
    for (size_t i = 0; i < http::detail::JsImportsMaxSpecifiers + 5; ++i) {
        many += "import 'x';";
    }
    auto r = http::detail::js_imports(many);
    EXPECT_TRUE(r.truncated);
    EXPECT_EQ(r.specifiers.size(), http::detail::JsImportsMaxSpecifiers);
    // a text past 16 MiB: none read
    std::string big(http::detail::JsImportsMaxBytes + 1, ' ');
    EXPECT_TRUE(http::detail::js_imports(big).truncated);
}

TEST(HttpAssets_Tests, FingerprintsIntegrityAndTheImportMap) {
    auto a = http::assets::load(site());
    ASSERT_TRUE(a) << a.error().message().as_string_view();
    EXPECT_EQ(a->size(), 6u);
    EXPECT_EQ(a->url("app.js"), "/assets/app.038b2d5b6354.js");
    EXPECT_EQ(a->url("lib/a.js"), "/assets/lib/a.50e51f1988f9.js");
    EXPECT_EQ(a->url("style.css"), "/assets/style.9767e91e9d4b.css");
    EXPECT_EQ(a->integrity("app.js"), "sha384-VqjOe59okD58yO2iMIIJdriXGoMkr8KbDAvITvs8Q0MEYjRcWb4f/fs9KHmGNjPJ");
    EXPECT_EQ(a->integrity("lib/c.js"), "sha384-eivGNT+Kr92cv3opUxqShtUct41wPCsU028FkLt1O8fKqEYzMtYyJpvy8cWLtah9");
    EXPECT_THROW(a->url("nope.js"), std::out_of_range);
    EXPECT_THROW(a->integrity("nope.js"), std::out_of_range);
    auto map = encoding::json::parse(a->import_map());
    ASSERT_TRUE(map);
    const auto& im = (*map)["imports"];
    EXPECT_EQ(im["/assets/app.js"].as_string(), "/assets/app.038b2d5b6354.js");
    EXPECT_EQ(im["app.js"].as_string(), "/assets/app.038b2d5b6354.js");
    EXPECT_EQ(im["/assets/lib/c.js"].as_string(), "/assets/lib/c.5d529a404213.js");
    EXPECT_EQ(im["/assets/style.css"].as_string(), "/assets/style.9767e91e9d4b.css");
    EXPECT_EQ(im.size(), 12u);   // six files, two keys each
    // the integrity of each fingerprinted URL (WHATWG HTML's "integrity" member)
    EXPECT_EQ((*map)["integrity"]["/assets/app.038b2d5b6354.js"].as_string(), "sha384-VqjOe59okD58yO2iMIIJdriXGoMkr8KbDAvITvs8Q0MEYjRcWb4f/fs9KHmGNjPJ");
    EXPECT_EQ((*map)["integrity"].size(), 6u);
    // the options' prefix
    auto b = http::assets::load(site(), {.prefix = "/static/v/"});
    EXPECT_EQ(b->url("app.js"), "/static/v/app.038b2d5b6354.js");
}

TEST(HttpAssets_Tests, PreloadOrder) {
    auto a = *http::assets::load(site());
    // app.js: a.js (and its c.js), then b.js; lazy.js is dynamic: never
    EXPECT_EQ(a.preload("app.js"),
              (vector<sgcl::string>{"/assets/lib/a.50e51f1988f9.js", "/assets/lib/c.5d529a404213.js", "/assets/lib/b.841b199f32a0.js"}));
    EXPECT_EQ(a.preload("lib/c.js"), vector<sgcl::string>());
    EXPECT_EQ(a.preload_links("lib/b.js"),
              "<link rel=\"modulepreload\" href=\"/assets/lib/c.5d529a404213.js\" integrity=\"sha384-eivGNT+Kr92cv3opUxqShtUct41wPCsU028FkLt1O8fKqEYzMtYyJpvy8cWLtah9\">");
    auto hints = a.early_hints("lib/a.js");
    EXPECT_EQ(hints.get_all("Link"), vector<sgcl::string>{"</assets/lib/c.5d529a404213.js>; rel=modulepreload"});
    // the graph off: none
    auto b = *http::assets::load(site(), {.module_graph = false});
    EXPECT_EQ(b.preload("app.js"), vector<sgcl::string>());
    // a cycle: each once
    auto t = io::memory_fs();
    put(t, "x.js", "import './y.js';");
    put(t, "y.js", "import './x.js'; import '/assets/z.js'; import '../out.js'; import 'https://cdn.example/q.js';");
    put(t, "z.js", "");
    auto c = *http::assets::load(t);
    EXPECT_EQ(c.preload("x.js").size(), 2u);
    EXPECT_EQ(c.preload("y.js").size(), 2u);
}

TEST(HttpAssets_Tests, ResolutionAsTheBrowsersImportMap) {
    // WHATWG HTML's resolve a module specifier against the map assets
    // makes: URL-like specifiers parsed against the module's URL (dot
    // segments, "%2e", ".." stopping at the root), matched as the browser
    // matches keys; a query, a fragment or another host matches none
    auto t = io::memory_fs();
    put(t, "lib/a.js",
        "import '../../assets/b.js';"       // up past lib, back into the prefix: /assets/b.js
        "import './x/./../c.js';"           // lib/c.js
        "import './%2e/d.js';"              // %2e is a dot: lib/d.js
        "import './e.js?v=1';"              // a query: no key, loaded as written
        "import './f.js#x';"                // a fragment: none either
        "import '//cdn.example/g.js';"      // another host
        "import 'h.js';"                    // bare: the name's key
        "import 'data:text/javascript,1';"  // an absolute URL
        "import '/../../../assets/i.js';");  // ".." at the root stays there: /assets/i.js
    for (const char* n : {"b.js", "lib/c.js", "lib/d.js", "lib/e.js", "lib/f.js", "g.js", "h.js", "i.js"}) {
        put(t, n, "");
    }
    auto a = *http::assets::load(t, {.compress = false});
    vector<sgcl::string> want;
    for (const char* n : {"b.js", "lib/c.js", "lib/d.js", "h.js", "i.js"}) {
        want.push_back(a.url(n));
    }
    EXPECT_EQ(a.preload("lib/a.js"), want);
}

TEST(HttpAssets_Tests, NamesAsUrls) {
    // a name's bytes a URL parser would read otherwise (# ? space %) are
    // percent-encoded in every URL made, and served by the name
    auto t = io::memory_fs();
    put(t, "a b#c?.js", "export const z = 1;");
    put(t, "100%.js", "import './a%20b%23c%3F.js';");
    auto a = *http::assets::load(t, {.compress = false});
    const std::string u = text(a.url("a b#c?.js"));
    EXPECT_TRUE(u.starts_with("/assets/a%20b%23c%3F.")) << u;
    EXPECT_TRUE(text(a.url("100%.js")).starts_with("/assets/100%25.")) << text(a.url("100%.js"));
    auto map = encoding::json::parse(a.import_map());
    EXPECT_EQ((*map)["imports"]["/assets/a%20b%23c%3F.js"].as_string(), u);
    EXPECT_EQ((*map)["imports"]["a b#c?.js"].as_string(), u);
    EXPECT_EQ(a.preload("100%.js"), vector<sgcl::string>{sgcl::string(u)});
    auto g = get(a.serve(), u.c_str());
    EXPECT_EQ(g.status, 200);
    EXPECT_EQ(g.body, "export const z = 1;");
    // a prefix that is no "/.../": refused (the map's values would be no URL strings)
    EXPECT_FALSE(http::assets::load(t, {.prefix = "assets/"}));
    EXPECT_FALSE(http::assets::load(t, {.prefix = "/assets"}));
    EXPECT_FALSE(http::assets::load(t, {.prefix = "//cdn/"}));
    EXPECT_TRUE(http::assets::load(t, {.prefix = "/"}));
}

TEST(HttpAssets_Tests, VariantsDecodeByTheTools) {
    const char* tools[3][2] = {{"/opt/homebrew/bin/brotli", "br"}, {"/opt/homebrew/bin/zstd", "zstd"}, {"/usr/bin/gzip", "gzip"}};
    for (auto& tool : tools) {
        if (!fsys::exists(tool[0])) {
            GTEST_SKIP() << tool[0] << " is this test's oracle";
        }
    }
    // a module large enough to be worth compressing: 64 KiB of mixed text
    std::string js;
    for (int i = 0; js.size() < 65536; ++i) {
        js += "export const v" + std::to_string(i) + " = \"" + std::to_string(i * 2654435761u) + "\";\n";
    }
    auto t = io::memory_fs();
    put(t, "big.js", js);
    put(t, "pic.png", std::string(1000, 'x'));   // not a text type: no variant
    auto a = *http::assets::load(t, {.brotli_level = 5, .zstd_level = 3});
    sgcl_test::TempDir dir("sgcl-assets");
    const std::string url = text(a.url("big.js"));
    for (auto& tool : tools) {
        auto g = get(a.serve(), url.c_str(), {{"Accept-Encoding", tool[1]}});
        ASSERT_EQ(g.status, 200);
        EXPECT_EQ(g.encoding, tool[1]);
        EXPECT_EQ(g.vary, "Accept-Encoding");
        EXPECT_LT(g.body.size(), js.size());
        const auto in = dir / "v.bin";
        const auto out = dir / "v.out";
        std::ofstream(in, std::ios::binary) << g.body;
        ASSERT_EQ(test_helpers::status_of(std::string(tool[0]) + " -d -c '" + in.string() + "' > '" + out.string() + "'", test_helpers::QueryCap), 0);
        std::ifstream back(out, std::ios::binary);
        std::stringstream b;
        b << back.rdbuf();
        EXPECT_EQ(b.str(), js) << tool[0];
    }
    auto png = get(a.serve(), text(a.url("pic.png")).c_str(), {{"Accept-Encoding", "br, gzip"}});
    EXPECT_EQ(png.encoding, "");
    EXPECT_EQ(png.vary, "");
}

TEST(HttpAssets_Tests, TheHandlersCaching) {
    auto a = *http::assets::load(site(), {.compress = false});
    const std::string url = text(a.url("app.js"));
    auto g = get(a.serve(), url.c_str());
    EXPECT_EQ(g.status, 200);
    EXPECT_EQ(g.body, AppJs);
    EXPECT_EQ(g.cache, "public, max-age=31536000, immutable");
    EXPECT_EQ(g.type, "text/javascript; charset=utf-8");
    EXPECT_EQ(g.etag.size(), 66u);   // "<64 hex>"
    EXPECT_EQ(get(a.serve(), url.c_str(), {{"If-None-Match", g.etag.c_str()}}).status, 304);
    // the logical name: no-cache
    auto logical = get(a.serve(), "/assets/app.js");
    EXPECT_EQ(logical.body, AppJs);
    EXPECT_EQ(logical.cache, "no-cache");
    EXPECT_EQ(get(a.serve(), "/assets/nope.js").status, 404);
    EXPECT_EQ(get(a.serve(), "/other/app.js").status, 404);
    EXPECT_EQ(get(a.serve(), "/assets/app.000000000000.js").status, 404);
    EXPECT_EQ(get(a.serve(), "/assets/lib%2Fa.js").status, 200);
    // an empty one: 404 for all
    EXPECT_EQ(get(http::assets().serve(), "/assets/app.js").status, 404);
}

TEST(HttpAssets_Tests, BuildThenFromManifestEqualsLoad) {
    auto tree = site();
    auto out = io::memory_fs();
    ASSERT_TRUE(http::assets::build(tree, out, {.brotli_level = 4, .zstd_level = 3}));
    EXPECT_TRUE(out.exists("manifest.json"));
    EXPECT_TRUE(out.exists("app.038b2d5b6354.js"));
    EXPECT_TRUE(out.exists("lib/a.50e51f1988f9.js"));
    auto loaded = *http::assets::load(tree, {.brotli_level = 4, .zstd_level = 3});
    auto built = http::assets::from_manifest(out);
    ASSERT_TRUE(built) << built.error().message().as_string_view();
    EXPECT_EQ(built->size(), loaded.size());
    for (const char* n : {"app.js", "lib/a.js", "lib/b.js", "lib/c.js", "lib/lazy.js", "style.css"}) {
        EXPECT_EQ(built->url(n), loaded.url(n));
        EXPECT_EQ(built->integrity(n), loaded.integrity(n));
        EXPECT_EQ(built->preload(n), loaded.preload(n));
    }
    EXPECT_EQ(built->import_map(), loaded.import_map());
    // a manifest whose file was changed: refused
    put(out, "lib/c.5d529a404213.js", "export default 4; // longer now");
    EXPECT_FALSE(http::assets::from_manifest(out));
    EXPECT_FALSE(http::assets::from_manifest(io::memory_fs()));
}

// The manifest's version is the integer 1 (DESIGN 857): a number whose value
// is 1 (1, 1.0, 1e0) passes; a string "1", a fraction 1.5 and a boolean true
// are refused, though as_int() converts each of them.
TEST(HttpAssets_Tests, ManifestVersionIsTheNumberOne) {
    auto out = io::memory_fs();
    ASSERT_TRUE(http::assets::build(site(), out, {.compress = false}));
    auto manifest = out.read_text("manifest.json");
    ASSERT_TRUE(manifest);
    const std::string original = text(*manifest);
    const std::string key = "\"version\": 1";
    const auto at = original.find(key);
    ASSERT_NE(at, std::string::npos) << original.substr(0, 80);
    const auto with = [&](const char* version) {
        std::string m = original;
        m.replace(at, key.size(), std::string("\"version\":") + version);
        put(out, "manifest.json", m);
        return bool(http::assets::from_manifest(out));
    };
    EXPECT_TRUE(with("1"));
    EXPECT_TRUE(with("1.0"));
    EXPECT_TRUE(with("1e0"));
    EXPECT_FALSE(with("\"1\""));
    EXPECT_FALSE(with("1.5"));
    EXPECT_FALSE(with("true"));
    EXPECT_FALSE(with("2"));
    EXPECT_FALSE(with("null"));
}

TEST(HttpAssets_Tests, Limits) {
    auto t = io::memory_fs();
    for (int i = 0; i < 5; ++i) {
        put(t, ("f" + std::to_string(i) + ".txt").c_str(), std::string(100, 'a'));
    }
    EXPECT_FALSE(http::assets::load(t, {.max_files = 4}));
    EXPECT_TRUE(http::assets::load(t, {.max_files = 5}));
    EXPECT_FALSE(http::assets::load(t, {.max_bytes = 499}));
    EXPECT_TRUE(http::assets::load(t, {.max_bytes = 500}));
    // the pattern
    auto css = http::assets::load(site(), {.pattern = "**/*.css"});
    EXPECT_EQ(css->size(), 1u);
    EXPECT_FALSE(http::assets::load(site(), {.pattern = "[unclosed"}));
}

TEST(HttpAssets_Tests, TemplateFunctions) {
    auto a = *http::assets::load(site(), {.compress = false});
    txt::stencil_functions f;
    a.add_functions(f);
    auto page = txt::html_stencil::parse(R"(<script type="importmap">{{ "" | importmap }}</script><link rel="stylesheet" href="{{ "style.css" | asset }}">)"
                                         R"({{ "app.js" | preload | safe_html }}<script type="module" src="{{ "app.js" | asset }}" integrity="{{ "app.js" | integrity }}"></script>)",
                                         f);
    ASSERT_TRUE(page) << page.error().message().as_string_view();
    const std::string out = text(page->render(txt::value()));
    EXPECT_NE(out.find("href=\"/assets/style.9767e91e9d4b.css\""), std::string::npos) << out;
    EXPECT_NE(out.find("src=\"/assets/app.038b2d5b6354.js\""), std::string::npos) << out;
    EXPECT_NE(out.find("integrity=\"sha384-VqjOe59okD58yO2iMIIJdriXGoMkr8KbDAvITvs8Q0MEYjRcWb4f/fs9KHmGNjPJ\""), std::string::npos) << out;
    EXPECT_NE(out.find("<link rel=\"modulepreload\" href=\"/assets/lib/a.50e51f1988f9.js\""), std::string::npos) << out;
    // the map as JSON in its script
    const size_t open = out.find("importmap\">") + 11;
    const size_t close = out.find("</script>", open);
    auto map = encoding::json::parse(sgcl::string(out.substr(open, close - open)));
    ASSERT_TRUE(map) << out.substr(open, close - open);
    EXPECT_EQ((*map)["imports"]["app.js"].as_string(), "/assets/app.038b2d5b6354.js");
    // an unknown name: the render throws
    auto bad = txt::html_stencil::parse(R"(<a href="{{ "nope.css" | asset }}">)", f);
    ASSERT_TRUE(bad);
    EXPECT_THROW((void)bad->render(txt::value()), std::out_of_range);
}

// What load costs per file of 16 KiB of text (mixed digits), the tree made
// apart (gen: the test's string of each file and memory_fs's copy of it,
// 44 KB a file, are the input's, not load's; counted with it they took the
// peak to 86.8 KB a file, past the bound). The managed meter counts what
// was allocated (no collection runs between): the file read (16 401 B in
// its buffer's size class) and the names, digests, entries and listing,
// 23.4 KB a file without the variants; its br, zstd and gzip as their
// outputs grew, the doubling's garbage with them, 19.1 KB (1.16 per byte,
// ~0.35 kept each): 42.5 KB a file (2.6 per byte) measured in Debug, bound
// 3 per byte + 2 KiB; what stays held is the file, its variants and the
// names, the sketch's 2.2 per byte. Allocated in all, the unmanaged ones
// too: each file compressed by three one-shot compressors whose contexts
// (brotli's and zstd's tables) are made and let go of per file, 728 KB a
// file measured: bound 1 MiB a file
TEST(HttpAssets_Tests, MemoryPerInputByteMemoryLinear) {
    if (!memory_meter::managed_counted) {
        GTEST_SKIP() << "managed memory is counted in Debug builds only";
    }
    auto gen = [](size_t n) {   // the tree, not measured
        auto t = io::memory_fs();
        std::string body;
        for (int i = 0; body.size() < 16384; ++i) {
            body += "const v" + std::to_string(i) + " = " + std::to_string(i * 2654435761u) + ";\n";
        }
        for (size_t i = 0; i < n; ++i) {
            put(t, ("f" + std::to_string(i) + ".js").c_str(), body + std::to_string(i));
        }
        return t;
    };
    EXPECT_MEMORY_LINEAR(gen,
                         [](const io::fs& t) {
                             auto a = http::assets::load(t, {.brotli_level = 1, .zstd_level = 1});
                             return a ? a->size() : 0;
                         },
                         memory_linearity::Options{.n = 16, .peak_per_unit = 3 * 16400 + 2048, .allocated_per_unit = 1024 * 1024});
}
