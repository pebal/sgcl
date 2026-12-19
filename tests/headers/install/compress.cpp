//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The installed library's compressed streams (install_check.cmake, DESIGN
// 931): every reader and writer of compress whose members the public class
// inherits from the library's explicit instantiations (CodecReader and
// CodecWriter: zstd, bzip2, lz4, snappy, brotli; InflateReader and
// DeflateWriter: gzip, flate, zlib), each of those members called in a round
// trip through each format, the plain forms and the tasks. Built from the prefix alone, against
// the shared library too: an instantiation the library does not export
// fails this program's link
#include <sgcl/compress/brotli.h>
#include <sgcl/compress/bzip2.h>
#include <sgcl/compress/flate.h>
#include <sgcl/compress/gzip.h>
#include <sgcl/compress/lz4.h>
#include <sgcl/compress/snappy.h>
#include <sgcl/compress/zlib.h>
#include <sgcl/compress/zstd.h>
#include <sgcl/core/vector.h>
#include <sgcl/io/stream.h>

#include <cstdio>
#include <cstring>

namespace {
    template<class W, class R>
    bool round_trip(const char* name) {
        const char text[] = "the same words, and the same words again, and the same words";
        sgcl::span<const sgcl::byte> plain(reinterpret_cast<const sgcl::byte*>(text), sizeof(text) - 1);
        // the plain forms
        sgcl::io::buffer packed;
        W w(packed);
        bool ok = w.write(plain).has_value() && w.flush().has_value() && w.close().has_value() && w.is_closed() &&
                  !w.last_error();
        sgcl::io::buffer other;
        w.reset(other);
        ok = ok && w.close().has_value();
        R r(packed);
        sgcl::byte back[256];
        size_t got = 0;
        for (;;) {
            auto n = r.read(sgcl::span<sgcl::byte>(back + got, sizeof(back) - got));
            if (!n || *n == 0) {
                ok = ok && n.has_value();
                break;
            }
            got += *n;
        }
        ok = ok && !r.last_error() && got == plain.size() && std::memcmp(back, text, got) == 0 && r.close().has_value();
        r.reset(other);
        // the task forms, waited for on this thread (an async write and read keep their buffers: managed ones)
        sgcl::io::buffer packed_async;
        W wa(packed_async);
        sgcl::vector<sgcl::byte> kept(plain.begin(), plain.end());
        ok = ok && wa.async_write(sgcl::slice<const sgcl::byte>(kept)).wait().has_value() &&
             wa.async_flush().wait().has_value() && wa.async_close().wait().has_value();
        R ra(packed_async);
        sgcl::vector<sgcl::byte> room(256);
        auto n = ra.async_read(room.as_slice()).wait();
        ok = ok && n && *n == plain.size() && std::memcmp(room.data(), text, *n) == 0 && ra.async_close().wait().has_value();
        if (!ok) {
            std::fprintf(stderr, "install_check_compress: %s does not read back what it wrote\n", name);
        }
        return ok;
    }
}

int main() {
    using namespace sgcl::compress;
    bool ok = round_trip<zstd::writer, zstd::reader>("zstd");
    ok = round_trip<bzip2::writer, bzip2::reader>("bzip2") && ok;
    ok = round_trip<lz4::writer, lz4::reader>("lz4") && ok;
    ok = round_trip<snappy::writer, snappy::reader>("snappy") && ok;
    ok = round_trip<brotli::writer, brotli::reader>("brotli") && ok;
    ok = round_trip<gzip::writer, gzip::reader>("gzip") && ok;
    ok = round_trip<flate::writer, flate::reader>("flate") && ok;
    ok = round_trip<zlib::writer, zlib::reader>("zlib") && ok;
    return ok ? 0 : 1;
}
