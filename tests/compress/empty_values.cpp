//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The readers and writers of compress refuse an empty io::reader or
// io::writer where they keep it (DESIGN 782): every constructor and every
// reset throws std::invalid_argument("sgcl::compress::<format>::<reader|
// writer>: an empty <reader|writer>") at the call, before anything is made
// or changed. On b593a7d4d each took the empty value, and the first read,
// write or close threw the empty value's logic_error later. What a move
// leaves keeps the answers its pages give (errc::closed, a close that closes
// nothing): those are tested in boundaries.cpp and closers.cpp.
#include <tests/types.h>
#include <sgcl/compress/brotli.h>
#include <sgcl/compress/bzip2.h>
#include <sgcl/compress/flate.h>
#include <sgcl/compress/gzip.h>
#include <sgcl/compress/lz4.h>
#include <sgcl/compress/lzma.h>
#include <sgcl/compress/lzw.h>
#include <sgcl/compress/snappy.h>
#include <sgcl/compress/tar.h>
#include <sgcl/compress/xz.h>
#include <sgcl/compress/zip.h>
#include <sgcl/compress/zlib.h>
#include <sgcl/compress/zstd.h>
#include <sgcl/io/stream.h>

#include <stdexcept>
#include <string>

using namespace sgcl;
using namespace sgcl::compress;

namespace {
    template<class F>
    std::string refused(F&& f) {
        try {
            f();
        } catch (const std::invalid_argument& e) {
            return e.what();
        }
        return {};
    }

    std::string message(const char* format, const char* kind) {
        return std::string("sgcl::compress::") + format + "::" + kind + ": an empty " + kind;
    }

    // The writer W made over an empty writer, each constructor; then reset
    // to an empty writer, after which the stream it had stays
    template<class W, class... A>
    void expect_writer(const char* format, A&&... more) {
        const io::writer empty;
        EXPECT_EQ(refused([&] { W w(empty, more...); }), message(format, "writer"));
        io::buffer out;
        W w(io::writer(out), more...);
        EXPECT_EQ(refused([&] { w.reset(empty); }), message(format, "writer"));
        ASSERT_TRUE(w.write("abc").has_value());   // the stream it had: reset changed nothing
        ASSERT_TRUE(w.close().has_value());
        EXPECT_GT(out.size(), 0u);
    }

    template<class R, class... A>
    void expect_reader(const char* format, A&&... more) {
        const io::reader empty;
        EXPECT_EQ(refused([&] { R r(empty, more...); }), message(format, "reader"));
        R r(io::reader(io::buffer()), more...);
        EXPECT_EQ(refused([&] { r.reset(empty); }), message(format, "reader"));
    }
}

static_assert(!noexcept(gzip::writer(std::declval<const io::writer&>())));
static_assert(!noexcept(gzip::reader(std::declval<const io::reader&>())));
static_assert(!noexcept(std::declval<zstd::reader&>().reset(std::declval<const io::reader&>())));
static_assert(!noexcept(std::declval<xz::writer&>().reset(std::declval<const io::writer&>())));
static_assert(!noexcept(tar::reader(std::declval<const io::reader&>())));
static_assert(!noexcept(zip::writer(std::declval<const io::writer&>())));

TEST(CompressEmptyValues_Tests, TheWritersRefuseAnEmptyWriter) {
    expect_writer<flate::writer>("flate");
    expect_writer<flate::writer>("flate", flate::options());
    expect_writer<gzip::writer>("gzip");
    expect_writer<gzip::writer>("gzip", gzip::options());
    expect_writer<zlib::writer>("zlib");
    expect_writer<zlib::writer>("zlib", zlib::options());
    expect_writer<brotli::writer>("brotli");
    expect_writer<brotli::writer>("brotli", brotli::options());
    expect_writer<lz4::writer>("lz4");
    expect_writer<lz4::writer>("lz4", lz4::options());
    expect_writer<snappy::writer>("snappy");
    expect_writer<zstd::writer>("zstd");
    expect_writer<zstd::writer>("zstd", zstd::options());
    expect_writer<bzip2::writer>("bzip2");
    expect_writer<bzip2::writer>("bzip2", bzip2::options());
    expect_writer<lzma::writer>("lzma");
    expect_writer<lzma::writer>("lzma", lzma::options());
    expect_writer<xz::writer>("xz");
    expect_writer<xz::writer>("xz", xz::options());
    expect_writer<lzw::writer>("lzw", lzw::order::lsb, 8);
}

TEST(CompressEmptyValues_Tests, TheReadersRefuseAnEmptyReader) {
    expect_reader<flate::reader>("flate");
    expect_reader<flate::reader>("flate", flate::options());
    expect_reader<gzip::reader>("gzip");
    expect_reader<gzip::reader>("gzip", gzip::single_member);
    expect_reader<zlib::reader>("zlib");
    expect_reader<zlib::reader>("zlib", zlib::options());
    expect_reader<brotli::reader>("brotli");
    expect_reader<brotli::reader>("brotli", limits());
    expect_reader<lz4::reader>("lz4");
    expect_reader<lz4::reader>("lz4", lz4::options());
    expect_reader<lz4::reader>("lz4", limits());
    expect_reader<lz4::reader>("lz4", lz4::options(), limits());
    expect_reader<snappy::reader>("snappy");
    expect_reader<zstd::reader>("zstd");
    expect_reader<zstd::reader>("zstd", zstd::options());
    expect_reader<zstd::reader>("zstd", limits());
    expect_reader<zstd::reader>("zstd", zstd::options(), limits());
    expect_reader<bzip2::reader>("bzip2");
    expect_reader<lzma::reader>("lzma");
    expect_reader<lzma::reader>("lzma", limits());
    expect_reader<xz::reader>("xz");
    expect_reader<xz::reader>("xz", limits());
    expect_reader<lzw::reader>("lzw", lzw::order::lsb, 8);
}

// The archives: tar's reader and writer, zip's writer (no reset)
TEST(CompressEmptyValues_Tests, TheArchivesRefuseAnEmptyValue) {
    const io::writer w;
    const io::reader r;
    EXPECT_EQ(refused([&] { tar::reader x(r); }), message("tar", "reader"));
    EXPECT_EQ(refused([&] { tar::writer x(w); }), message("tar", "writer"));
    EXPECT_EQ(refused([&] { zip::writer x(w); }), message("zip", "writer"));
    EXPECT_EQ(refused([&] { zip::writer x(w, zip::options()); }), message("zip", "writer"));
}
