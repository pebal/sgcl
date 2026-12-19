//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// mime and data_url (mime.h). Against Go (tools/mime_oracle.go writes
// mime_tests.h): ParseMediaType of named and four thousand random texts,
// FormatMediaType of each kind of value, DetectContentType of every
// signature cut, extended and mutated and of four thousand random byte
// strings, TypeByExtension of Go's built-in table. Every place the two
// differ by design is a category held to by name, and each category must
// show up. Then the boundaries: the empty type, a moved one, new versions,
// equality, the table's edges, the 512 bytes sniffing reads, data: URLs as
// RFC 2397 and WHATWG Fetch read them, and their round trip; what
// data_url::to_string writes opened by Python's urllib.request.
#include <tests/encoding/common.h>
#include <tests/encoding/mime_tests.h>
#if !defined(_WIN32)
#include <tests/encoding/reference_runs.h>
#endif

#include <algorithm>
#include <regex>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

using namespace sgcl::encoding;

namespace {
    // The answer as the oracle writes it: the type, then \x1f name=value
    // for each parameter sorted by name; "!" for a failure
    std::string answer(const sgcl::expected<mime, error>& m) {
        if (!m) {
            return "!";
        }
        std::vector<std::pair<std::string, std::string>> v;
        for (const auto& p : m->params()) {
            v.emplace_back(std::string(p.name.as_string_view()), std::string(p.value.as_string_view()));
        }
        std::sort(v.begin(), v.end());
        std::string s(m->essence().as_string_view());
        for (auto& [k, x] : v) {
            s += '\x1f';
            s += k;
            s += '=';
            s += x;
        }
        return s;
    }

    std::string drop_backslashes(std::string s) {
        s.erase(std::remove(s.begin(), s.end(), '\\'), s.end());
        return s;
    }

    sgcl::vector<byte> bytes(std::string_view s) {
        return sgcl::vector<byte>(sgcl::from_range, sgcl::span<const byte>(reinterpret_cast<const byte*>(s.data()), s.size()));
    }

    std::string text_of(const sgcl::slice<const byte>& b) {
        return std::string(reinterpret_cast<const char*>(b.data()), b.size());
    }
}

// Go's ParseMediaType, where both take the text: the same type and the
// same parameters. Three differences by design:
//   - Go takes a type without '/' ("attachment; filename=x"): it reads
//     Content-Disposition with the same function; a mime is type/subtype;
//   - a backslash inside quotes before a character that is no tspecial
//     ("a\b") Go keeps, for the file names of an old browser; RFC 2045's
//     quoted-pair, as WHATWG's quoted string, takes the character after it;
//   - a section given both plain and extended (a*0=x; a*0*=...) Go reads as
//     the plain one; here it is no one value, duplicate_key;
//   - an extended value that does not decode (a % without two digits) Go
//     reads as an empty value; here it gives way to a plain one of the name,
//     or the parameter is left out.
TEST(Mime_Tests, ParseAsGoReadsIt) {
    size_t same = 0, no_slash = 0, backslash = 0, both = 0, undecodable = 0;
    const std::regex bad_percent(R"(\*=[^;]*%([^0-9A-Fa-f;]|[0-9A-Fa-f]?(;|$)))");
    const std::regex sections(R"(([A-Za-z]+)\*([0-9]+)=[\s\S]*;\s*\1\*\2\*=|([A-Za-z]+)\*([0-9]+)\*=[\s\S]*;\s*\3\*\4=)", std::regex::icase);
    for (const auto& c : mime_oracle::parses) {
        auto m = mime::parse(string(c.text));
        const std::string mine = answer(m);
        if (mine == c.read) {
            ++same;
            if (m) {
                // what it writes reads back as the same type
                auto again = mime::parse(m->to_string());
                ASSERT_TRUE(again) << c.text;
                EXPECT_EQ(*again, *m) << c.text;
            } else {
                EXPECT_LE(m.error().offset(), c.text.size()) << c.text;
            }
            continue;
        }
        ASSERT_NE(c.read, "!") << "taken here, refused by Go: " << c.text;
        if (!m && c.read.substr(0, c.read.find('\x1f')).find('/') == std::string_view::npos) {
            ++no_slash;
            EXPECT_EQ(m.error().code(), errc::syntax);
        } else if (m && std::string(c.text).find('\\') != std::string::npos && drop_backslashes(mine) == drop_backslashes(std::string(c.read))) {
            ++backslash;
        } else if (!m && m.error().code() == errc::duplicate_key && std::regex_search(std::string(c.text), sections)) {
            ++both;
        } else if (m && std::string_view(c.text).find("*=") != std::string_view::npos && std::regex_search(std::string(c.text), bad_percent)) {
            ++undecodable;
        } else {
            ADD_FAILURE() << c.text << ": Go " << c.read << ", here " << mine;
        }
    }
    EXPECT_GT(same, 3000u);
    EXPECT_GT(no_slash, 0u);
    EXPECT_GT(backslash, 0u);
    EXPECT_GT(both, 0u);
    EXPECT_GT(undecodable, 0u);
}

TEST(Mime_Tests, FormatAsGoWritesIt) {
    for (const auto& c : mime_oracle::formats) {
        auto m = mime(string(c.type)).with_param(string(c.name), string(c.value));
        EXPECT_EQ(m.to_string(), string(c.written)) << c.value;
        auto back = mime::parse(m.to_string());
        ASSERT_TRUE(back);
        EXPECT_EQ(*back->param(string(c.name)), string(c.value));
    }
}

// Go's DetectContentType. Three differences, where WHATWG's table has a
// row Go's has not: the UTF-16 byte order marks (text/plain with the
// charset), .snd (audio/basic), and WebM, which WHATWG tells from another
// Matroska by its DocType and Go does not (every EBML header is video/webm)
TEST(Mime_Tests, SniffAsGoAndWhatwg) {
    size_t same = 0, utf16 = 0, snd = 0, webm = 0;
    for (const auto& c : mime_oracle::sniffs) {
        const string t = mime::sniff(bytes(c.data));
        EXPECT_EQ(mime::sniff(string(c.data)), t);
        if (t == string(c.type)) {
            ++same;
            continue;
        }
        const std::string_view d = c.data;
        if (d.substr(0, 2) == "\xFE\xFF" && t == "text/plain; charset=utf-16be") {
            ++utf16;
        } else if (d.substr(0, 2) == "\xFF\xFE" && t == "text/plain; charset=utf-16le") {
            ++utf16;
        } else if (d.substr(0, 4) == ".snd" && t == "audio/basic") {
            ++snd;
        } else if (d.substr(0, 4) == "\x1A\x45\xDF\xA3" && c.type == "video/webm") {
            ++webm;
        } else {
            ADD_FAILURE() << "Go " << c.type << ", here " << t << " (" << c.data.size() << " bytes)";
        }
    }
    EXPECT_GT(same, 4500u);
    EXPECT_GT(utf16, 0u);
    EXPECT_GT(snd, 0u);
    EXPECT_GT(webm, 0u);
}

// Go's built-in table, but .xml: Go reads the machine's mime.types over its
// own table, and macOS's /etc/apache2/mime.types names it application/xml;
// the table here keeps the built-in text/xml
TEST(Mime_Tests, TypesByExtensionAsGo) {
    for (const auto& c : mime_oracle::extensions) {
        if (sgcl::encoding::detail::mime_iequal(c.ext, ".xml")) {
            continue;
        }
        EXPECT_EQ(mime::type_by_extension(string(c.ext)), string(c.type)) << c.ext;
    }
    EXPECT_EQ(mime::type_by_extension(".xml"), "text/xml; charset=utf-8");
}

TEST(Mime_Tests, ReadsTheParts) {
    auto m = mime::parse("Text/HTML; Charset=\"UTF-8\"; q=0.5");
    ASSERT_TRUE(m);
    EXPECT_EQ(m->type(), "text");
    EXPECT_EQ(m->subtype(), "html");
    EXPECT_EQ(m->essence(), "text/html");
    ASSERT_EQ(m->params().size(), 2u);
    EXPECT_EQ(m->params()[0].name, "charset");
    EXPECT_EQ(m->params()[0].value, "UTF-8");
    EXPECT_EQ(*m->param("CHARSET"), "UTF-8");
    EXPECT_EQ(m->param("none"), sgcl::nullopt);
    EXPECT_FALSE(m->empty());
    EXPECT_EQ(m->to_string(), "text/html; charset=UTF-8; q=0.5");
    // RFC 2231: continuations joined, the extended form decoded
    auto r = mime::parse("application/x-stuff; title*0*=us-ascii'en'This%20is%20even%20more%20; title*1*=%2A%2A%2Afun%2A%2A%2A%20; title*2=\"isn't it!\"");
    ASSERT_TRUE(r);
    EXPECT_EQ(*r->param("title"), "This is even more ***fun*** isn't it!");
    auto u = mime::parse("text/plain; name*=UTF-8''%C5%BC%C3%B3%C5%82w.txt");
    ASSERT_TRUE(u);
    EXPECT_EQ(*u->param("name"), "\xC5\xBC\xC3\xB3\xC5\x82w.txt");
    EXPECT_EQ(u->to_string(), "text/plain; name*=utf-8''%C5%BC%C3%B3%C5%82w.txt");
    // a charset that is neither UTF-8 nor US-ASCII: left out
    auto l = mime::parse("text/plain; name*=iso-8859-1''%E9; x=1");
    ASSERT_TRUE(l);
    EXPECT_EQ(l->param("name"), sgcl::nullopt);
    EXPECT_EQ(*l->param("x"), "1");
}

TEST(Mime_Tests, RefusesWithThePlace) {
    struct Case {
        const char* text;
        errc code;
        uint64_t at;
    };
    for (const Case& c : {Case{"", errc::syntax, 0}, Case{"   ", errc::syntax, 3}, Case{"text", errc::syntax, 4},
                          Case{"text/", errc::syntax, 5}, Case{"/html", errc::syntax, 0}, Case{"te xt/html", errc::syntax, 2},
                          Case{"text/html x", errc::syntax, 10}, Case{"text/html; =x", errc::syntax, 11},
                          Case{"text/html; a", errc::syntax, 12}, Case{"text/html; a=", errc::syntax, 13},
                          Case{"text/html; a=\"x", errc::unexpected_end, 15}, Case{"text/html; a=b c", errc::syntax, 15},
                          Case{"text/html; a=1; A=2", errc::duplicate_key, 16}, Case{"text/html; a=\"x\ny\"", errc::syntax, 15},
                          Case{"text/html; a=\xC3\xA9", errc::syntax, 13}}) {
        auto m = mime::parse(c.text);
        ASSERT_FALSE(m) << c.text;
        EXPECT_EQ(m.error().code(), c.code) << c.text;
        EXPECT_EQ(m.error().offset(), c.at) << c.text;
    }
    EXPECT_EQ(mime::parse("text/html; a=1; A=2").error().message(), "offset 16: the parameter 'a' named twice");
    EXPECT_THROW(mime("not a type"), sgcl::bad_expected_access<error>);
    // found by the fuzz harness: an escaped line break is a line break; a
    // parameter of no name ("*=") and one whose section is no number are left
    // out (the second once overflowed the section's number)
    EXPECT_EQ(mime::parse("a/b; c=\"x\\\ny\"").error().offset(), 10u);
    EXPECT_EQ(mime::parse("a/b; *=us-ascii'en'x; c=d")->params().size(), 1u);
    EXPECT_EQ(mime::parse("a/b; t*0tle*0*x'en'y%17itle*1=\" z\"")->params().size(), 0u);
    // the same piece twice with the same value is taken once, as Go takes it
    auto twice = mime::parse("a/b; c=d; C=d");
    ASSERT_TRUE(twice);
    EXPECT_EQ(twice->params().size(), 1u);
}

// The parameters' pieces are put in their names' order to be joined: what
// the text's order decides stays the text's (the parameters' order, the
// failure reported first), and the joining's choices are as before
TEST(Mime_Tests, ThePiecesJoinedTheTextsOrderKept) {
    // the parameters in the order of their first pieces, whatever the names'
    auto m = mime::parse("a/b; z=1; a=2; m*1=c; m*0=b");
    ASSERT_TRUE(m);
    ASSERT_EQ(m->params().size(), 3u);
    EXPECT_EQ(m->params()[0].name, "z");
    EXPECT_EQ(m->params()[1].name, "a");
    EXPECT_EQ(m->params()[2].name, "m");
    EXPECT_EQ(m->params()[2].value, "bc");
    auto t = mime::parse("a/b; t*1=y; u=1; t*0=x");
    ASSERT_TRUE(t);
    ASSERT_EQ(t->params().size(), 2u);
    EXPECT_EQ(t->params()[0].name, "t");
    EXPECT_EQ(t->params()[0].value, "xy");
    EXPECT_EQ(t->params()[1].name, "u");
    // a section given twice with the same value is taken once
    EXPECT_EQ(*mime::parse("a/b; t*0=x; t*1=y; t*0=x")->param("t"), "xy");
    // an extended single form that does not decode gives way to the
    // sections, sections that do not decode to the plain value, and a gap
    // ends the sections
    EXPECT_EQ(*mime::parse("a/b; n*=bad; n*0=p; n*1=q; n=z")->param("n"), "pq");
    EXPECT_EQ(*mime::parse("a/b; n*=bad; n*0*=bad; n=z")->param("n"), "z");
    EXPECT_EQ(*mime::parse("a/b; n*0=p; n*2=r")->param("n"), "p");
    // the first failure in the text is the one reported: a parameter of two
    // values before a syntax error after it, and of two such parameters the
    // one whose second piece comes first, whatever the names' order
    auto d = mime::parse("a/b; c=1; c=2; @");
    ASSERT_FALSE(d);
    EXPECT_EQ(d.error().code(), errc::duplicate_key);
    EXPECT_EQ(d.error().offset(), 10u);
    EXPECT_EQ(mime::parse("a/b; y*0*=2; x=1; y*0=1; x=2").error().message(), "offset 18: the parameter 'y' named twice");
    EXPECT_EQ(mime::parse("a/b; x*0=1; y=1; x*0*=2; y=2").error().message(), "offset 17: the parameter 'x' named twice");
    EXPECT_EQ(mime::parse("a/b; x=1; y=1; y=1; x=2; y=3").error().message(), "offset 20: the parameter 'x' named twice");
}

TEST(Mime_Tests, TheEmptyTypeAndAMovedOne) {
    mime none;
    EXPECT_TRUE(none.empty());
    EXPECT_EQ(none.to_string(), "");
    EXPECT_EQ(none.essence(), "");
    EXPECT_EQ(none.type(), "");
    EXPECT_EQ(none.params().size(), 0u);
    EXPECT_EQ(none.param("x"), sgcl::nullopt);
    EXPECT_EQ(none, mime());
    EXPECT_EQ(none.with_param("a", "b").to_string(), "");
    mime m("text/plain; charset=utf-8");
    mime moved = std::move(m);
    EXPECT_EQ(moved.to_string(), "text/plain; charset=utf-8");
    EXPECT_FALSE(m.empty());   // a move is a copy of the word: the type stays readable
    mime& self = moved;
    moved = self;
    EXPECT_EQ(moved.essence(), "text/plain");
}

TEST(Mime_Tests, NewVersionsAndEquality) {
    mime m("text/plain; charset=utf-8");
    auto a = m.with_param("Format", "flowed");
    EXPECT_EQ(a.to_string(), "text/plain; charset=utf-8; format=flowed");
    EXPECT_EQ(m.to_string(), "text/plain; charset=utf-8");   // m unchanged
    auto b = a.with_param("CHARSET", "us-ascii");
    EXPECT_EQ(b.to_string(), "text/plain; charset=us-ascii; format=flowed");   // in its place
    EXPECT_EQ(b.without_param("Charset").to_string(), "text/plain; format=flowed");
    EXPECT_EQ(b.without_param("none"), b);
    EXPECT_THROW(m.with_param("a b", "x"), sgcl::invalid_argument);
    EXPECT_THROW(m.with_param("", "x"), sgcl::invalid_argument);
    EXPECT_EQ(m.with_param("e", "").to_string(), "text/plain; charset=utf-8; e=\"\"");
    // a line break can only be written in RFC 2231's extended form
    auto broken = m.with_param("x", "a\r\nb");
    EXPECT_EQ(broken.to_string(), "text/plain; charset=utf-8; x*=utf-8''a%0D%0Ab");
    EXPECT_EQ(*mime::parse(broken.to_string())->param("x"), "a\r\nb");
    // the order of the parameters is not compared, their values are exactly
    EXPECT_EQ(mime("a/b; x=1; y=2"), mime("A/B; Y=2; X=1"));
    EXPECT_NE(mime("a/b; x=1"), mime("a/b; x=2"));
    EXPECT_NE(mime("a/b; x=a"), mime("a/b; x=A"));
    EXPECT_NE(mime("a/b; x=1"), mime("a/b"));
    EXPECT_NE(mime("a/b"), mime("a/c"));
}

TEST(Mime_Tests, EssenceOf) {
    EXPECT_EQ(mime::essence_of("Application/JSON ; charset=x"), "application/json");
    EXPECT_EQ(mime::essence_of("  text/event-stream"), "text/event-stream");
    EXPECT_EQ(mime::essence_of(""), "");
    EXPECT_EQ(mime::essence_of(";a=b"), "");
    EXPECT_EQ(mime::essence_of("not checked at all"), "not checked at all");
}

TEST(Mime_Tests, TheTableOfExtensions) {
    EXPECT_EQ(mime::type_by_extension("photo.JPG"), "image/jpeg");
    EXPECT_EQ(mime::type_by_extension(".jpg"), "image/jpeg");
    EXPECT_EQ(mime::type_by_extension("a/b.tar.gz"), "application/gzip");
    EXPECT_EQ(mime::type_by_extension("jpg"), "");   // a name with no extension
    EXPECT_EQ(mime::type_by_extension(""), "");
    EXPECT_EQ(mime::type_by_extension("."), "");
    EXPECT_EQ(mime::type_by_extension("x."), "");
    EXPECT_EQ(mime::type_by_extension("dir.d/noext"), "");
    EXPECT_EQ(mime::type_by_extension("dir.d\\noext"), "");
    EXPECT_EQ(mime::type_by_extension("x.webmanifest"), "application/manifest+json");
    EXPECT_EQ(mime::type_by_extension("x.verylongextensionname"), "");
    EXPECT_EQ(mime::type_by_extension("x.unknown"), "");
    // the types net and email had before, kept
    for (auto [ext, type] : {std::pair{"md", "text/markdown; charset=utf-8"}, std::pair{"ico", "image/vnd.microsoft.icon"},
                             std::pair{"gz", "application/gzip"}, std::pair{"7z", "application/x-7z-compressed"}, std::pair{"wav", "audio/wav"},
                             std::pair{"heic", "image/heic"}, std::pair{"csv", "text/csv; charset=utf-8"}, std::pair{"ogg", "audio/ogg"}}) {
        EXPECT_EQ(mime::type_by_extension(string("f.") + ext), type);
    }
    auto j = mime::extensions_by_type("IMAGE/JPEG; q=1");
    ASSERT_EQ(j.size(), 2u);
    EXPECT_EQ(j[0], ".jpeg");
    EXPECT_EQ(j[1], ".jpg");
    EXPECT_EQ(mime::extensions_by_type("text/html").size(), 2u);
    EXPECT_TRUE(mime::extensions_by_type("x/unknown").empty());
    EXPECT_TRUE(mime::extensions_by_type("").empty());
    // every type of the table goes back to its extension
    for (const auto& x : sgcl::encoding::detail::MimeExtensions) {
        auto e = mime::extensions_by_type(x.type);
        EXPECT_TRUE(std::find(e.begin(), e.end(), string(std::string(".") + std::string(x.ext))) != e.end()) << x.ext;
        EXPECT_EQ(mime::type_by_extension(string(std::string("F.") + std::string(x.ext))), x.type);
    }
}

TEST(Mime_Tests, SniffReadsTheFirst512Bytes) {
    EXPECT_EQ(mime::sniff(string()), "text/plain; charset=utf-8");
    EXPECT_EQ(mime::sniff(sgcl::span<const byte>()), "text/plain; charset=utf-8");
    EXPECT_EQ(mime::sniff(string(std::string(511, ' ') + "<p>")), "text/plain; charset=utf-8");
    EXPECT_EQ(mime::sniff(string(std::string(507, ' ') + "<p> ")), "text/html; charset=utf-8");
    std::string late(600, 'a');
    late[600 - 1] = '\x01';   // a binary byte past 512 is not read
    EXPECT_EQ(mime::sniff(string(late)), "text/plain; charset=utf-8");
    late[511] = '\x01';
    EXPECT_EQ(mime::sniff(string(late)), "application/octet-stream");
    EXPECT_EQ(mime::sniff(string("\x1A\x45\xDF\xA3\x9F\x42\x82\x84webm")), "video/webm");
    EXPECT_EQ(mime::sniff(string("\x1A\x45\xDF\xA3\x9F\x42\x82\x88matroska")), "application/octet-stream");
    EXPECT_EQ(mime::sniff(string("\xFE\xFF\x00h")), "text/plain; charset=utf-16be");
}

// RFC 2397's examples, and the rules of WHATWG Fetch's data: URL processor
TEST(DataUrl_Tests, Reads) {
    struct Case {
        const char* url;
        const char* type;
        std::string_view bytes;
    };
    for (const Case& c : {Case{"data:,A%20brief%20note", "text/plain; charset=US-ASCII", "A brief note"},
                          Case{"data:text/plain;charset=iso-8859-7,%be%d3%be", "text/plain; charset=iso-8859-7", "\xbe\xd3\xbe"},
                          Case{"DATA:,X", "text/plain; charset=US-ASCII", "X"},
                          Case{"  data:,X  ", "text/plain; charset=US-ASCII", "X"},
                          Case{"data:,X#frag", "text/plain; charset=US-ASCII", "X"},
                          Case{"data:text/html    ;charset=x   ,", "text/html; charset=x", ""},
                          Case{"data:,%FF", "text/plain; charset=US-ASCII", "\xFF"},
                          Case{"data:,%zz%4", "text/plain; charset=US-ASCII", "%zz%4"},
                          Case{"data:;base64,WA", "text/plain; charset=US-ASCII", "X"},
                          Case{"data:;charset=x,X", "text/plain; charset=x", "X"},
                          Case{"data:IMAGE/gif;CHARSET=x,%C2%B1", "image/gif; charset=x", "\xC2\xB1"},
                          Case{"data:text/plain;base64,W%20A", "text/plain", "X"},
                          Case{"data:;base64,W%0CA", "text/plain; charset=US-ASCII", "X"},
                          Case{"data:;base64,WA==", "text/plain; charset=US-ASCII", "X"},
                          Case{"data:;BASE64,YQ", "text/plain; charset=US-ASCII", "a"},
                          Case{"data:;base64,ab", "text/plain; charset=US-ASCII", "i"},
                          Case{"data:text/plain;base64 ,WA", "text/plain", "X"},
                          Case{"data:text/plain; base64,WA", "text/plain", "X"},
                          Case{"data://test/,X", "text/plain; charset=US-ASCII", "X"},
                          Case{"data:a/b;base64x,WA", "text/plain; charset=US-ASCII", "WA"},
                          Case{"data:,", "text/plain; charset=US-ASCII", ""}}) {
        auto d = data_url::parse(c.url);
        ASSERT_TRUE(d) << c.url << ": " << d.error().message();
        EXPECT_EQ(d->type().to_string(), c.type) << c.url;
        EXPECT_EQ(text_of(d->bytes()), c.bytes) << c.url;
        EXPECT_EQ(d->text(), string(c.bytes)) << c.url;
        // what it writes reads back as the same
        auto back = data_url::parse(d->to_string());
        ASSERT_TRUE(back) << d->to_string();
        EXPECT_EQ(back->type(), d->type()) << c.url;
        EXPECT_EQ(text_of(back->bytes()), c.bytes) << c.url;
    }
}

TEST(DataUrl_Tests, Refuses) {
    struct Case {
        const char* url;
        errc code;
    };
    for (const Case& c : {Case{"", errc::syntax}, Case{"data:", errc::syntax}, Case{"data:text/html", errc::syntax},
                          Case{"http://x/,y", errc::syntax}, Case{"dat:,x", errc::syntax},
                          Case{"data:;base64,WA=", errc::invalid_character}, Case{"data:;base64,WA===", errc::invalid_character},
                          Case{"data:;base64,a", errc::invalid_character}, Case{"data:;base64,W*A", errc::invalid_character}}) {
        auto d = data_url::parse(c.url);
        ASSERT_FALSE(d) << c.url;
        EXPECT_EQ(d.error().code(), c.code) << c.url;
    }
    EXPECT_THROW(data_url("no"), sgcl::bad_expected_access<error>);
}

TEST(DataUrl_Tests, MadeAndWritten) {
    data_url none;
    EXPECT_EQ(none.type().to_string(), "text/plain; charset=US-ASCII");
    EXPECT_EQ(none.bytes().size(), 0u);
    EXPECT_EQ(none.to_string(), "data:text/plain;charset=US-ASCII;base64,");
    const std::string png = "\x89PNG\r\n\x1a\n";
    data_url d(mime("image/png"), bytes(png));
    EXPECT_EQ(d.to_string(), "data:image/png;base64,iVBORw0KGgo=");
    data_url q(mime("text/plain").with_param("name", "a b;c"), bytes("hi"));
    EXPECT_EQ(q.to_string(), "data:text/plain;name=\"a b;c\";base64,aGk=");
    data_url comma(mime("text/plain").with_param("name", "a,b"), bytes("hi"));
    EXPECT_EQ(comma.to_string(), "data:text/plain;name*=utf-8''a%2Cb;base64,aGk=");
    EXPECT_EQ(*data_url::parse(comma.to_string())->type().param("name"), "a,b");
    // a '#' would end the URL (found by the fuzz harness)
    data_url hash(mime("text/plain").with_param("name", "a#b"), bytes("hi"));
    EXPECT_EQ(hash.to_string(), "data:text/plain;name*=utf-8''a%23b;base64,aGk=");
    EXPECT_EQ(*data_url::parse(hash.to_string())->type().param("name"), "a#b");
    auto back = data_url::parse(q.to_string());
    ASSERT_TRUE(back);
    EXPECT_EQ(*back->type().param("name"), "a b;c");
    data_url moved = std::move(d);
    EXPECT_EQ(text_of(moved.bytes()), png);
    // every byte in the base64 of every length
    for (size_t n : {0, 1, 2, 3, 4, 255, 1000}) {
        std::string all;
        for (size_t i = 0; i < n; ++i) {
            all += char(i * 7 + 3);
        }
        data_url x(mime("application/octet-stream"), bytes(all));
        auto y = data_url::parse(x.to_string());
        ASSERT_TRUE(y);
        EXPECT_EQ(text_of(y->bytes()), all);
    }
}

#if !defined(_WIN32)
// data_url::to_string opened by Python's urllib.request (inventory 1273,
// encoding.21; tests/encoding/oracle/data_url_read.py, one query for every
// URL): the media type and each parameter the response's headers give, and
// the bytes it reads, equal to what was written. The writer writes the
// base64 form alone; the percent-encoded form it writes is that of a
// parameter's value past ASCII or holding ',', '#' or a control (RFC 2231's
// extended form, which email reads), beside a quoted value and a token.
// Bytes of every value, an empty body, text, a body of 3000 bytes. No value
// both starts and ends with '"': Python's email takes such quotes off a
// second time (data_url_read.py). Runs in about 0.1 s.
TEST(DataUrl_Tests, OpenedByPythonUrllib) {
    const std::string python = enc_ref::first_of({"python3"});
    if (python.empty()) {
        GTEST_SKIP() << "no python3";
    }
    std::string every(256, '\0');
    for (int i = 0; i < 256; ++i) {
        every[size_t(i)] = char(i);
    }
    std::string large;
    for (size_t i = 0; i < 3000; ++i) {
        large += char((i * 131 + i / 7) & 0xFF);
    }
    struct Case {
        mime type;
        std::string body;
    };
    const Case cases[] = {
        {mime("text/plain"), "a,b\n1,2\n"},
        {mime("application/octet-stream"), every},
        {mime("application/octet-stream"), ""},
        {mime("image/png"), large},
        {mime("text/csv").with_param("header", "present"), "x"},
        {mime("text/plain").with_param("charset", "utf-8").with_param("format", "flowed"), "za\xc5\xbc\xc3\xb3\xc5\x82\xc4\x87"},
        {mime("text/plain").with_param("name", "a b;c"), "hi"},
        {mime("text/plain").with_param("name", "say \"hi\" \\ back"), "hi"},
        {mime("text/plain").with_param("name", ""), "empty value"},
        {mime("text/plain").with_param("name", "a,b"), "comma"},
        {mime("text/plain").with_param("name", "a#b"), "hash"},
        {mime("text/plain").with_param("name", "100%"), "percent"},
        {mime("text/plain").with_param("name", "tab\there"), "control"},
        {mime("text/plain").with_param("name", "za\xc5\xbc\xc3\xb3\xc5\x82\xc4\x87 \xe6\x97\xa5\xe6\x9c\xac"), "past ASCII"},
        {mime("application/vnd.example+json").with_param("q", "=+/?&"), "{}"},
        {mime("multipart/form-data").with_param("boundary", "----x y"), "--"},
    };
    sgcl_test::TempDir dir("data-url-urllib");
    std::string urls;
    std::vector<std::string> want;
    for (const Case& c : cases) {
        data_url d(c.type, bytes(c.body));
        const string u = d.to_string();
        ASSERT_EQ(u.as_string_view().find('\n'), std::string_view::npos) << u.as_string_view();
        urls += std::string(u.as_string_view()) + "\n";
        std::string w(c.type.essence().as_string_view());
        for (const auto& p : c.type.params()) {
            w += ";" + std::string(p.name.as_string_view()) + "=" + std::string(sgcl::encoding::hex::encode(p.value.as_span()).as_string_view());
        }
        want.push_back(w + "\t" + std::string(sgcl::encoding::hex::encode(bytes(c.body)).as_string_view()));
    }
    enc_ref::put(dir.path() / "urls.txt", urls);
    enc_ref::runs runs("data_url by urllib");
    auto r = runs(python + " -I " + enc_ref::q(enc_ref::source("tests/encoding/oracle/data_url_read.py")) + " " +
                  enc_ref::q((dir.path() / "urls.txt").string()), 60);
    ASSERT_EQ(r.status, 0) << r.err;
    std::istringstream got(r.out);
    std::string line;
    size_t i = 0;
    for (; std::getline(got, line); ++i) {
        ASSERT_LT(i, want.size());
        EXPECT_EQ(line, want[i]) << "case " << i;
    }
    EXPECT_EQ(i, want.size());
}
#endif
