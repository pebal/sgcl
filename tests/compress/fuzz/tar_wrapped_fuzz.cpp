//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// What tar::extract reads before the tar reader: the wrapper told by the
// first bytes (gzip, xz, bzip2, zstd, lz4, or none) and the stream of that
// format read through to its end, as tar_each reads it. Twice: the input as
// it is, its first bytes deciding the wrapper; and the input after its
// first byte wrapped by the compressor that byte names, which the reader
// must take back: the same entries and data as the plain bytes give (a
// trap otherwise).
#include <sgcl/compress/compress.h>
#include <tests/fuzz/input.h>
#include <tests/fuzz/memory.h>

#include <algorithm>
#include <cstring>
#include <string>
#include <vector>

namespace {
    using namespace sgcl;
    namespace tar = compress::tar;
    using compress::detail::TarWrap;

    // Bytes outside the managed heap, read a piece at a time
    struct memory {
    public:
        using families = sgcl::families<io::family::reader>;

        const std::byte* p;
        size_t n;
        size_t at = 0;

        expected<size_t, io::error> read(span<std::byte> b) {
            size_t k = std::min(b.size(), n - at);
            std::memcpy(b.data(), p + at, k);
            at += k;
            return k;
        }
    };

    void check(bool ok) {
        if (!ok) {
            __builtin_trap();
        }
    }

    // The entries' names and data a reader gives, and whether it ended
    // without an error (the stream drained to its end, as tar_each does)
    struct Listing {
        std::string text;
        bool ok = true;
    };

    Listing read_through(const io::reader& input, bool drain) {
        Listing out;
        tar::reader r(input);
        for (int k = 0; k < 64; ++k) {
            auto e = r.next();
            if (!e) {
                (void)e.error().message();
                out.ok = false;
                return out;
            }
            if (!*e) {
                break;
            }
            out.text += std::string((*e)->name.as_string_view());
            out.text += '\0';
            std::byte buf[4096];
            size_t got = 0;
            while (got < (1u << 20)) {
                auto n = r.read(buf);
                if (!n) {
                    out.ok = false;
                    return out;
                }
                if (*n == 0) {
                    break;
                }
                out.text.append(reinterpret_cast<const char*>(buf), *n);
                got += *n;
                sgcl_fuzz::output(*n);   // what the library produced (tests/fuzz/memory.h)
            }
        }
        if (drain) {
            auto rest = io::copy(io::discard, input);
            out.ok = bool(rest);
            sgcl_fuzz::output(rest ? size_t(*rest) : 0);
        }
        return out;
    }

    vector<std::byte> wrapped(TarWrap w, span<const std::byte> data) {
        switch (w) {
            case TarWrap::gzip: return compress::gzip::compress(data);
            case TarWrap::xz: return compress::xz::compress(data, compress::xz::options{.level = 0});
            case TarWrap::bzip2: return compress::bzip2::compress(data, compress::bzip2::options{.level = 1});
            case TarWrap::zstd: return compress::zstd::compress(data);
            default: return compress::lz4::compress(data);
        }
    }
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    // the bytes as they are: the wrapper by their first bytes
    {
        TarWrap w = compress::detail::tar_wrap_of(data, size);
        io::reader in(memory{reinterpret_cast<const std::byte*>(data), size});
        (void)read_through(compress::detail::tar_input(in, w), w != TarWrap::none);
    }
    if (size < 1 || size > (64u << 10)) {
        return 0;
    }
    // the rest wrapped by the format the first byte names: read back the same
    const TarWrap w = TarWrap(1 + data[0] % 5);
    sgcl_fuzz::exact rest(data + 1, size - 1);
    span<const std::byte> plain(reinterpret_cast<const std::byte*>(rest.data()), rest.size());
    Listing want = read_through(io::reader(memory{plain.data(), plain.size()}), false);
    auto packed = wrapped(w, plain);
    sgcl_fuzz::output(packed.size());
    sgcl_fuzz::exact exact_packed(packed.data(), packed.size());
    span<const std::byte> p(reinterpret_cast<const std::byte*>(exact_packed.data()), exact_packed.size());
    check(compress::detail::tar_wrap_of(reinterpret_cast<const unsigned char*>(exact_packed.data()), exact_packed.size()) == w);
    Listing got = read_through(compress::detail::tar_input(io::reader(memory{p.data(), p.size()}), w), want.ok);
    // the same reading of the same bytes: ended where the plain bytes ended, failed where they failed
    check(got.ok == want.ok && got.text == want.text);
    return 0;
}
