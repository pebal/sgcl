//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// What compress::error's message says of text from outside, and gzip's
// header bound (DESIGN 1016, the module review's C4 and D1).
//
// An entry's name from the data (zip, tar, 7z) or from the caller ("no
// entry ...") reaches message() through core's escape (RULES 4 "Errors"):
// an ESC, a CR or LF, a BEL written as \xHH, valid UTF-8 kept. On
// 34ecd489d the name went in as it was: "zip: entry evil<ESC>[2J<LF>FAKE
// LOG LINE: CRC-32 mismatch" (the review's probe).
//
// gzip: a header's name or comment that ends past the header's first 1 MiB
// (GzipFormat::MaxHeader, the stream reader's bound already) is
// errc::too_large in memory and in a stream alike, and decompress throws
// nothing (noexcept). On 34ecd489d a name of any length was taken in
// memory (one past 2 GiB threw length_error from its conversion), and a
// stream took one whose NUL lay past 1 MiB when a read brought it.
#include <tests/compress/common.h>

#include <string>
#include <string_view>
#include <utility>

using namespace compress_test;
namespace zip = compress::zip;
namespace tar = compress::tar;
namespace sevenzip = compress::sevenzip;
using compress::errc;

namespace {
    sgcl::span<const std::byte> view(const std::string& s) {
        return sgcl::span<const std::byte>(reinterpret_cast<const std::byte*>(s.data()), s.size());
    }

    // Whether every byte is printable ASCII, 0x20 to 0x7E
    bool printable(std::string_view s) {
        for (unsigned char c : s) {
            if (c < 0x20 || c > 0x7E) {
                return false;
            }
        }
        return true;
    }

    const std::string evil = "evil\x1b[2J\nFAKE LOG LINE\r\x07";

    // The first byte of `what` in the bytes changed
    void flip(sgcl::vector<std::byte>& v, std::string_view what) {
        const std::string_view all(reinterpret_cast<const char*>(v.data()), v.size());
        const size_t at = all.find(what);
        ASSERT_NE(at, std::string_view::npos);
        v[at] = std::byte(uint8_t(v[at]) ^ 0x20);
    }

    sgcl::vector<std::byte> copy_of(sgcl::slice<const std::byte> d) {
        return sgcl::vector<std::byte>(sgcl::from_range, d);
    }
}

TEST(CompressErrorText_Tests, AZipEntrysNameIsEscaped) {
    sgcl::io::buffer b;
    {
        zip::writer w{sgcl::io::writer(b)};
        zip::entry e;
        e.name = sgcl::string(evil);
        e.method = zip::method::store;
        auto ew = w.create(e);
        ASSERT_TRUE(ew);
        ASSERT_TRUE(ew->write(view("hello world, the stored data")));
        ASSERT_TRUE(ew->close());
        ASSERT_TRUE(w.close());
    }
    auto v = copy_of(b.data());
    flip(v, "hello");
    auto a = zip::archive::from(v.as_slice());
    ASSERT_TRUE(a);
    auto r = a->read(a->entries()[0]);
    ASSERT_FALSE(r);
    EXPECT_EQ(r.error().code(), errc::checksum);
    const std::string m(r.error().message().as_string_view());
    EXPECT_TRUE(printable(m)) << m;
    EXPECT_NE(m.find("evil\\x1B[2J\\x0AFAKE LOG LINE\\x0D\\x07"), std::string::npos) << m;
    // the same failure through the entry's reader: io's error, whose
    // message escapes the name it gives as its path
    auto rd = a->reader(a->entries()[0]);
    ASSERT_TRUE(rd);
    auto all = rd->read_all();
    ASSERT_FALSE(all);
    const std::string io_text(all.error().message().as_string_view());
    EXPECT_TRUE(printable(io_text)) << io_text;
    // the caller's name, in "no entry ..."
    auto none = a->read(std::string_view("no\x1b]0;such\n"));
    ASSERT_FALSE(none);
    EXPECT_EQ(none.error().code(), errc::invalid_argument);
    const std::string nm(none.error().message().as_string_view());
    EXPECT_TRUE(printable(nm)) << nm;
    EXPECT_NE(nm.find("no\\x1B]0;such\\x0A"), std::string::npos) << nm;
    auto no_reader = a->reader(std::string_view("x\ny"));
    ASSERT_FALSE(no_reader);
    EXPECT_TRUE(printable(std::string(no_reader.error().message().as_string_view())));
}

TEST(CompressErrorText_Tests, ATarEntrysNameIsEscaped) {
    sgcl::io::buffer t;
    {
        tar::writer tw{sgcl::io::writer(t)};
        tar::entry te;
        te.name = sgcl::string("x\x1b]0;pwned\x07\nINJECT");
        te.size = 1000;
        te.mode = sgcl::io::permissions(0644);
        ASSERT_TRUE(tw.write_header(te));
        const std::string d(100, 'a');
        ASSERT_TRUE(tw.write(view(d)));   // cut short: 900 bytes missing
    }
    auto v = copy_of(t.data());
    tar::reader tr{sgcl::io::reader(sgcl::io::buffer(sgcl::span<const std::byte>(v.data(), v.size())))};
    auto n = tr.next();
    ASSERT_TRUE(n);
    ASSERT_TRUE(*n);
    EXPECT_FALSE(tr.read_all());
    ASSERT_TRUE(tr.last_error());
    const std::string m(tr.last_error()->message().as_string_view());
    EXPECT_TRUE(printable(m)) << m;
    EXPECT_NE(m.find("x\\x1B]0;pwned\\x07\\x0AINJECT"), std::string::npos) << m;
}

TEST(CompressErrorText_Tests, ASevenZipEntrysNameIsEscaped) {
    sgcl::io::buffer b;
    {
        // two entries in one folder: the first one's CRC-32 is checked at
        // its end, before the folder's
        sevenzip::writer w(b, sevenzip::options{.method = sevenzip::method::copy});
        w.add(std::string_view(evil), view("hello world, the stored data"));
        w.add("after", view("the folder's second entry"));
        ASSERT_TRUE(w.close());
    }
    auto v = copy_of(b.data());
    flip(v, "hello");
    auto a = sevenzip::archive::from(v.as_slice());
    ASSERT_TRUE(a) << a.error().message();
    auto r = a->read(a->entries()[0]);
    ASSERT_FALSE(r);
    const std::string m(r.error().message().as_string_view());
    EXPECT_TRUE(printable(m)) << m;
    EXPECT_NE(m.find("evil\\x1B[2J\\x0AFAKE LOG LINE\\x0D\\x07"), std::string::npos) << m;
    auto none = a->read(std::string_view("no\x1b[1m\n"));
    ASSERT_FALSE(none);
    const std::string nm(none.error().message().as_string_view());
    EXPECT_TRUE(printable(nm)) << nm;
}

// Valid UTF-8 stays readable (RULES 4 "Errors", DESIGN 1050): only what a
// terminal or a log would act on, and bytes that are not UTF-8, are escaped
TEST(CompressErrorText_Tests, ANameInUtf8StaysReadable) {
    sgcl::io::buffer b;
    {
        zip::writer w{sgcl::io::writer(b)};
        ASSERT_TRUE(w.add(sgcl::string("zażółć.txt"), view("data")));
        ASSERT_TRUE(w.close());
    }
    auto a = zip::archive::from(b.data());
    ASSERT_TRUE(a);
    auto none = a->read(std::string_view("gęś\xff\xc2\x9b.txt"));
    ASSERT_FALSE(none);
    const std::string m(none.error().message().as_string_view());
    EXPECT_NE(m.find("gęś\\xFF\\xC2\\x9B.txt"), std::string::npos) << m;
}

namespace {
    // A gzip member whose name is n bytes: its NUL at byte 10 + n
    sgcl::vector<std::byte> gzip_named(size_t n) {
        compress::gzip::options o;
        o.header.name = sgcl::string(std::string(n, 'n'));
        return compress::gzip::compress(view("the data after a long name"), o);
    }

    sgcl::expected<sgcl::vector<std::byte>, sgcl::io::error> streamed(const sgcl::vector<std::byte>& g) {
        compress::gzip::reader r{sgcl::io::reader(sgcl::io::buffer(sgcl::span<const std::byte>(g.data(), g.size())))};
        return r.read_all();
    }
}

// The header's bound, 1 MiB (GzipFormat::MaxHeader): a name whose NUL is
// the header's last byte inside it is read, one a byte longer is refused,
// in memory and in a stream
TEST(CompressGzipHeader_Tests, ANameOnePastTheBound) {
    constexpr size_t MaxHeader = size_t(1) << 20;
    const auto inside = gzip_named(MaxHeader - 11);   // the NUL at MaxHeader - 1
    const auto past = gzip_named(MaxHeader - 10);     // the NUL at MaxHeader
    auto ok = compress::gzip::decompress(inside);
    ASSERT_TRUE(ok) << ok.error().message();
    EXPECT_EQ(text(*ok), "the data after a long name");
    auto refused = compress::gzip::decompress(past);
    ASSERT_FALSE(refused) << "a name past the header's bound, in memory";
    EXPECT_EQ(refused.error().code(), errc::too_large) << refused.error().message();
    auto s_ok = streamed(inside);
    ASSERT_TRUE(s_ok) << s_ok.error().message();
    EXPECT_EQ(text(*s_ok), "the data after a long name");
    auto s_refused = streamed(past);
    ASSERT_FALSE(s_refused) << "a name past the header's bound, in a stream";
    EXPECT_EQ(s_refused.error().code(), compress::make_error_code(errc::too_large)) << s_refused.error().message();
    // a comment the same way
    compress::gzip::options o;
    o.header.comment = sgcl::string(std::string(MaxHeader - 10, 'c'));
    auto c = compress::gzip::decompress(compress::gzip::compress(view("x"), o));
    ASSERT_FALSE(c);
    EXPECT_EQ(c.error().code(), errc::too_large);
    // nothing thrown: data from outside fails through expected
    EXPECT_TRUE(noexcept(compress::gzip::decompress(std::declval<sgcl::span<const std::byte>>())));
    EXPECT_TRUE(noexcept(compress::gzip::decompress(std::declval<sgcl::span<const std::byte>>(), std::declval<const compress::limits&>())));
}
