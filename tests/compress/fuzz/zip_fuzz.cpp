//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The zip reader on any bytes: the archive opened from memory with a
// password ("pw": WinZip AES and ZipCrypto entries decrypted), every entry
// read whole (under a limit) and through its reader. The same bytes opened
// again through an io::random_source of the input's own (DESIGN 790: a
// class of the program's, reading at offsets): the invariant is that the
// two give the same entries and the same data, or the same error, at the
// open and at every read. Before it, the writer: the input cut into entries
// by its own bytes, each of a method (every one the writer writes) chosen
// by them, the archive AES-encrypted when the first byte says so, read back
// the same.
#include <sgcl/compress/compress.h>
#include <tests/fuzz/input.h>
#include <tests/fuzz/memory.h>

#include <cstring>
#include <string>
#include <vector>

namespace {
    // The input's bytes read at offsets, as a source of the program's: the
    // value copies it into one managed object; it points into libFuzzer's
    // buffer, which lives for the whole input
    struct InputSource {
        using families = sgcl::families<sgcl::io::family::reader_at, sgcl::io::family::seeker>;

        const uint8_t* data;
        size_t size;

        sgcl::expected<size_t, sgcl::io::error> read_at(sgcl::span<std::byte> out, uint64_t offset) const {
            if (offset >= size) {
                return size_t(0);
            }
            size_t n = std::min<size_t>(out.size(), size - size_t(offset));
            std::memcpy(out.data(), data + offset, n);
            return n;
        }

        sgcl::expected<uint64_t, sgcl::io::error> seek(int64_t, sgcl::io::seek_from) const {
            return uint64_t(0);
        }

        sgcl::expected<uint64_t, sgcl::io::error> stream_size() const {
            return uint64_t(size);
        }
    };

    template<class R>
    bool same(const R& a, const R& b) {
        if (bool(a) != bool(b)) {
            return false;
        }
        if (!a) {
            return a.error().code() == b.error().code() && a.error().message() == b.error().message();
        }
        return a->size() == b->size() && std::memcmp(a->data(), b->data(), a->size()) == 0;
    }
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    using namespace sgcl;
    // the writer: the input cut into entries by its own bytes, written,
    // and read back whole
    {
        namespace zip = compress::zip;
        static const zip::method methods[] = {zip::method::store, zip::method::deflate, zip::method::bzip2, zip::method::lzma, zip::method::zstd, zip::method::xz};
        zip::options o;
        if (size && (data[0] & 0xC0) == 0xC0) {
            o.password = "pw";
            o.encryption = zip::encryption(uint8_t(zip::encryption::aes128) + data[0] % 3);
        }
        io::buffer sink;
        compress::zip::writer w(sink, o);
        std::vector<std::string> parts;
        for (size_t at = 0, k = 0; at < size && k < (o.password ? 2 : 8); ++k) {
            size_t n = std::min<size_t>(size - at, 1 + data[at] * 7u);
            parts.emplace_back(reinterpret_cast<const char*>(data) + at, n);
            compress::zip::entry e;
            e.name = string("f" + std::to_string(k));
            e.method = methods[data[at] % 6];
            auto ew = w.create(e);
            // the encoder reads a buffer of the part's own size (tests/fuzz/input.h)
            const sgcl_fuzz::exact part(parts.back());
            if (!ew || !ew->write(part.bytes())) {
                __builtin_trap();
            }
            at += n;
        }
        if (!w.close()) {
            __builtin_trap();
        }
        sgcl_fuzz::output(sink.size());   // what the library produced (tests/fuzz/memory.h)
        auto back = compress::zip::archive::from(sink.data(), o);
        if (!back || back->entries().size() != parts.size()) {
            __builtin_trap();
        }
        for (size_t k = 0; k < parts.size(); ++k) {
            auto got = back->read(back->entries()[k]);
            sgcl_fuzz::output(got ? got->size() : 0);
            if (!got || std::string(reinterpret_cast<const char*>(got->data()), got->size()) != parts[k]) {
                __builtin_trap();
            }
        }
    }
    compress::zip::options with_password;
    with_password.password = "pw";
    const sgcl_fuzz::exact input(data, size);   // the owner the kept slice holds (DESIGN 825, 832)
    auto a = compress::zip::archive::from(input.bytes(), with_password);
    auto b = compress::zip::archive::open(io::random_source(InputSource{data, size}), with_password);
    if (bool(a) != bool(b) || (!a && (a.error().code() != b.error().code() || a.error().message() != b.error().message()))) {
        __builtin_trap();   // the open through a source is the open from memory
    }
    if (!a) {
        return 0;
    }
    if (a->entries().size() != b->entries().size() || a->comment() != b->comment()) {
        __builtin_trap();
    }
    size_t k = 0, aes = 0;
    for (auto& e : a->entries()) {
        if (++k > 64) {
            break;
        }
        // an AES entry costs a PBKDF2 of 1000 rounds: four an input
        if (e.encryption >= compress::zip::encryption::aes128 && e.encryption <= compress::zip::encryption::aes256 && ++aes > 4) {
            continue;
        }
        (void)e.is_local();
        auto whole = a->read(e, compress::limits{uint64_t(1) << 22});
        sgcl_fuzz::output(whole ? whole->size() : 0);
        const auto& f = b->entries()[k - 1];
        if (f.name != e.name || f.size != e.size || f.offset != e.offset || f.method != e.method) {
            __builtin_trap();
        }
        auto through = b->read(f, compress::limits{uint64_t(1) << 22});
        sgcl_fuzz::output(through ? through->size() : 0);
        if (!same(whole, through)) {
            __builtin_trap();   // the same data, or the same error
        }
        auto r = a->reader(e);
        if (r) {
            std::byte buf[1024];
            for (size_t guard = 0; guard < 4096; ++guard) {
                auto n = r->read(buf);
                if (!n || *n == 0) {
                    break;
                }
                sgcl_fuzz::output(*n);
            }
        }
    }
    return 0;
}
