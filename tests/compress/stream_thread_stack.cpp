//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The form a thread uses, `x.async_read(…).wait()` on a stream on the
// thread's own stack (DESIGN 866, 872): the task runs on a worker, which
// writes the stream's state, never this stack. A build with assertions
// checks every tracked word stored (RULES 3.1). On f923d6e62 the streams
// were objects of their own, members and all on this stack, and the worker
// stored their members there (the source's value, the error of the damaged
// stream, the managed input block). The file uses only what the streams
// had before they were handles, so that it builds on the old code too.
#include <tests/compress/common.h>
#include <sgcl/async.h>

#include <string>

using namespace compress_test;
using sgcl::byte;
using sgcl::slice;
using sgcl::span;

namespace {
    std::string plain_text() {
        std::string s;
        for (int i = 0; i < 9000; ++i) {
            s += "line " + std::to_string(i * 7919 % 1000) + " of the text\n";
        }
        return s;
    }

    std::string contents(const io::buffer& b) {
        auto d = b.data();
        return std::string(reinterpret_cast<const char*>(d.data()), d.size());
    }

    // A reader on this stack: its first read a task's, waited for, the rest
    // a thread's; a damaged stream's error found by the task, then again by
    // a thread's read
    template<class Make>
    void reader_on_the_stack(const std::string& packed, const std::string& plain, Make make) {
        sgcl::vector<byte> block(1000);   // an async read keeps its buffer: a managed one
        {
            io::buffer in(bytes(packed));
            auto r = make(io::reader(in));
            auto first = r.async_read(block.as_slice()).wait();
            ASSERT_TRUE(first);
            std::string got(reinterpret_cast<const char*>(block.data()), *first);
            for (;;) {
                auto n = r.read(span<byte>(block.data(), block.size()));
                ASSERT_TRUE(n);
                if (*n == 0) {
                    break;
                }
                got.append(reinterpret_cast<const char*>(block.data()), *n);
            }
            EXPECT_EQ(got, plain);
        }
        {
            io::buffer in(bytes(packed.substr(0, packed.size() / 2)));
            auto r = make(io::reader(in));
            std::string got;
            for (;;) {
                auto n = r.async_read(block.as_slice()).wait();
                if (!n) {
                    break;
                }
                ASSERT_NE(*n, 0u);   // cut short: an error before the end
            }
            auto again = r.read(span<byte>(block.data(), block.size()));
            EXPECT_FALSE(again);
        }
    }

    // A writer on this stack: a task's writes and close, waited for
    template<class Make>
    std::string writer_on_the_stack(const std::string& plain, Make make) {
        io::buffer out;
        sgcl::vector<byte> data = bytes(plain);
        {
            auto w = make(io::writer(out));
            EXPECT_TRUE(w.async_write(data.as_slice(0, data.size() / 2)).wait());
            EXPECT_TRUE(w.async_write(data.as_slice(data.size() / 2)).wait());
            EXPECT_TRUE(w.async_close().wait());
        }
        return contents(out);
    }
}

TEST(CompressStreamThreadStack_Tests, ReadersOnAThreadsStackDrivenByTheirTaskForm) {
    const std::string plain = plain_text();
    const auto data = bytes(plain);
    reader_on_the_stack(text(compress::flate::compress(data)), plain, [](const io::reader& in) { return compress::flate::reader(in); });
    reader_on_the_stack(text(compress::zlib::compress(data)), plain, [](const io::reader& in) { return compress::zlib::reader(in); });
    reader_on_the_stack(text(compress::gzip::compress(data)), plain, [](const io::reader& in) { return compress::gzip::reader(in); });
    reader_on_the_stack(text(compress::brotli::compress(data)), plain, [](const io::reader& in) { return compress::brotli::reader(in); });
    reader_on_the_stack(text(compress::lz4::compress(data)), plain, [](const io::reader& in) { return compress::lz4::reader(in); });
    reader_on_the_stack(text(compress::snappy::compress(data)), plain, [](const io::reader& in) { return compress::snappy::reader(in); });
    reader_on_the_stack(text(compress::zstd::compress(data)), plain, [](const io::reader& in) { return compress::zstd::reader(in); });
    reader_on_the_stack(text(compress::bzip2::compress(data)), plain, [](const io::reader& in) { return compress::bzip2::reader(in); });
    reader_on_the_stack(text(compress::lzma::compress(data)), plain, [](const io::reader& in) { return compress::lzma::reader(in); });
    reader_on_the_stack(text(compress::xz::compress(data)), plain, [](const io::reader& in) { return compress::xz::reader(in); });
    reader_on_the_stack(text(compress::lzw::compress(data, compress::lzw::order::lsb, 8)), plain,
                        [](const io::reader& in) { return compress::lzw::reader(in, compress::lzw::order::lsb, 8); });
    sgcl::async::scheduler::stop();
}

TEST(CompressStreamThreadStack_Tests, WritersOnAThreadsStackDrivenByTheirTaskForm) {
    const std::string plain = plain_text();
    auto un = [](auto r) { return text(r.value()); };
    EXPECT_EQ(un(compress::flate::decompress(bytes(writer_on_the_stack(plain, [](const io::writer& o) { return compress::flate::writer(o); })))), plain);
    EXPECT_EQ(un(compress::gzip::decompress(bytes(writer_on_the_stack(plain, [](const io::writer& o) { return compress::gzip::writer(o); })))), plain);
    EXPECT_EQ(un(compress::zstd::decompress(bytes(writer_on_the_stack(plain, [](const io::writer& o) { return compress::zstd::writer(o); })))), plain);
    EXPECT_EQ(un(compress::bzip2::decompress(bytes(writer_on_the_stack(plain, [](const io::writer& o) { return compress::bzip2::writer(o); })))), plain);
    EXPECT_EQ(un(compress::lzma::decompress(bytes(writer_on_the_stack(plain, [](const io::writer& o) { return compress::lzma::writer(o); })))), plain);
    EXPECT_EQ(un(compress::xz::decompress(bytes(writer_on_the_stack(plain, [](const io::writer& o) { return compress::xz::writer(o); })))), plain);
    EXPECT_EQ(un(compress::lzw::decompress(
                  bytes(writer_on_the_stack(plain, [](const io::writer& o) { return compress::lzw::writer(o, compress::lzw::order::lsb, 8); })),
                  compress::lzw::order::lsb, 8)),
              plain);
    sgcl::async::scheduler::stop();
}

TEST(CompressStreamThreadStack_Tests, ArchivesOnAThreadsStackDrivenByTheirTaskForm) {
    io::buffer out;
    {
        compress::tar::writer w(out);
        compress::tar::entry e;
        e.name = "a.txt";
        e.size = 3;
        EXPECT_TRUE(w.async_write_header(e).wait());
        sgcl::vector<byte> abc = bytes("abc");
        EXPECT_TRUE(w.async_write(abc.as_slice()).wait());
        EXPECT_TRUE(w.async_close().wait());
    }
    {
        io::buffer in(bytes(contents(out)));
        compress::tar::reader r{io::reader(in)};
        auto e = r.async_next().wait();
        ASSERT_TRUE(e && *e);
        EXPECT_EQ((*e)->name, "a.txt");
        sgcl::vector<byte> b(16);
        auto n = r.async_read(b.as_slice()).wait();
        ASSERT_TRUE(n);
        EXPECT_EQ(*n, 3u);
        auto end = r.async_next().wait();
        ASSERT_TRUE(end);
        EXPECT_FALSE(*end);
    }
    io::buffer zipped;
    {
        compress::zip::writer w(zipped);
        sgcl::vector<byte> abc = bytes("abc");
        EXPECT_TRUE(w.async_add(sgcl::string("a.txt"), abc.as_slice()).wait());
        EXPECT_TRUE(w.async_close().wait());
    }
    auto a = compress::zip::archive::from(zipped.data());
    ASSERT_TRUE(a);
    EXPECT_EQ(text(*a->read("a.txt")), "abc");
    sgcl::async::scheduler::stop();
}
