//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The writers of compress, round trip: any data written in pieces of the
// sizes the input gives (flushes between them where a format has them),
// at the level and with the options it gives, into an io::buffer, then
// read back by the format's reader in pieces of other sizes: the bytes
// must be the data. For the archives, entries (files written in pieces,
// directories, links) and their data must come back as written, whichever
// way the archive writer's family took them (add, async_add, a directory
// by a trailing '/', close or async_close; DESIGN 1023).
//
//   deflate, gzip (a header with a name and a comment; a name of the
//   data's first bytes reads back as written when it is UTF-8), zlib (a
//   dictionary from the input, both sides), lzma (small dictionaries, lc/lp/pb), xz (a
//   check, a BCJ filter or Delta), tar, zip (stored and deflated entries)
//
// The streams the writers make are read by the reference libraries too
// (DESIGN 562): deflate, gzip and zlib (with its dictionary) by zlib, lzma
// by liblzma's lzma_alone_decoder (where lc + lp is at most 4, as liblzma
// asks of LZMA1 too), xz by its lzma_stream_decoder (every check and
// filter): each must end there with the data.
//
// The 7z writer has its own harness (sevenzip_writer_fuzz.cpp). The input:
// the format, the level, a byte of flags, four piece sizes (1..2041), then
// the data (for the archives: entries of a kind byte, a length and data).
//
//   tests/fuzz/run.sh tests/compress/fuzz/writers_fuzz.cpp 300
//   (zlib and liblzma linked by run.sh from the includes below, libs.sh)
#include <sgcl/compress/flate.h>
#include <sgcl/compress/gzip.h>
#include <sgcl/compress/lzma.h>
#include <sgcl/compress/tar.h>
#include <tests/fuzz/input.h>
#include <sgcl/compress/xz.h>
#include <sgcl/compress/zip.h>
#include <sgcl/compress/zlib.h>
#include <sgcl/core/utf8.h>
#include <tests/fuzz/input.h>
#include <tests/fuzz/memory.h>

#include <lzma.h>
#include <zlib.h>

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

namespace {
    using namespace sgcl;

    void check(bool ok) {
        if (!ok) {
            __builtin_trap();
        }
    }

    // The input's bytes for a write, which keeps nothing of them
    span<const byte> span_of(const uint8_t* p, size_t n) {
        return span<const byte>(reinterpret_cast<const byte*>(p), n);
    }

    struct Pieces {
        size_t size[4];
        size_t at = 0;

        size_t next() {
            return size[at++ % 4];
        }
    };

    // The data into w in pieces, a flush now and then where the writer
    // has one; then closed
    template<class W>
    void write_all(W& w, const uint8_t* p, size_t n, Pieces pz, uint8_t flags) {
        size_t piece = 0;
        for (size_t i = 0; i < n;) {
            const size_t take = std::min(pz.next(), n - i);
            check(w.write(span_of(p + i, take)).has_value());
            i += take;
            if constexpr (requires { w.flush(); }) {
                if ((flags >> (piece++ % 8)) & 1) {
                    check(w.flush().has_value());
                }
            }
        }
        check(w.close().has_value());
    }

    // r read to its end in pieces, compared with the data
    template<class R>
    void read_back(R& r, const uint8_t* p, size_t n, Pieces pz) {
        std::vector<uint8_t> got;
        std::vector<uint8_t> b(2048);
        for (;;) {
            const size_t want = pz.next();
            auto k = r.read(span<byte>(reinterpret_cast<byte*>(b.data()), want));
            check(k.has_value());
            if (*k == 0) {
                break;
            }
            got.insert(got.end(), b.begin(), b.begin() + *k);
            check(got.size() <= n);
        }
        check(got.size() == n && (n == 0 || std::memcmp(got.data(), p, n) == 0));
    }

    // zlib's reading of a stream (bits: -15 raw, 15 zlib, 31 gzip), with
    // the dictionary when it asks for one: the stream must end, every byte
    // of it taken, with the data
    void zlib_reads(const io::buffer& b, int bits, span<const byte> dict, const uint8_t* p, size_t n) {
        sgcl_fuzz::unmetered off;   // zlib's memory is not the library's (tests/fuzz/memory.h)
        auto in = b.data();
        z_stream d{};
        check(inflateInit2(&d, bits) == Z_OK);
        if (bits < 0 && !dict.empty()) {
            check(inflateSetDictionary(&d, reinterpret_cast<const Bytef*>(dict.data()), uInt(dict.size())) == Z_OK);
        }
        d.next_in = reinterpret_cast<Bytef*>(const_cast<byte*>(in.data()));
        d.avail_in = uInt(in.size());
        std::vector<uint8_t> out(n + 1);
        d.next_out = out.data();
        d.avail_out = uInt(out.size());
        int st = inflate(&d, Z_FINISH);
        if (st == Z_NEED_DICT) {
            check(inflateSetDictionary(&d, reinterpret_cast<const Bytef*>(dict.data()), uInt(dict.size())) == Z_OK);
            st = inflate(&d, Z_FINISH);
        }
        const size_t got = out.size() - d.avail_out;
        const bool all = d.avail_in == 0;
        inflateEnd(&d);
        check(st == Z_STREAM_END && all && got == n && (n == 0 || std::memcmp(out.data(), p, n) == 0));
    }

    // liblzma's reading of a stream: .lzma by lzma_alone_decoder, .xz by
    // lzma_stream_decoder; the stream must end, every byte taken, with the
    // data
    void liblzma_reads(const io::buffer& b, bool alone, const uint8_t* p, size_t n) {
        sgcl_fuzz::unmetered off;   // liblzma's memory is not the library's
        auto in = b.data();
        lzma_stream s = LZMA_STREAM_INIT;
        check((alone ? lzma_alone_decoder(&s, UINT64_MAX) : lzma_stream_decoder(&s, UINT64_MAX, 0)) == LZMA_OK);
        s.next_in = reinterpret_cast<const uint8_t*>(in.data());
        s.avail_in = in.size();
        std::vector<uint8_t> out(n + 1);
        s.next_out = out.data();
        s.avail_out = out.size();
        lzma_ret st = lzma_code(&s, LZMA_FINISH);
        const size_t got = out.size() - s.avail_out;
        const bool all = s.avail_in == 0;
        lzma_end(&s);
        check(st == LZMA_STREAM_END && all && got == n && (n == 0 || std::memcmp(out.data(), p, n) == 0));
    }

    struct Input {
        const uint8_t* p;
        size_t n;
        size_t at = 0;

        uint8_t byte() {
            return at < n ? p[at++] : 0;
        }

        std::string take(size_t k) {
            k = std::min(k, n - at);
            std::string s(reinterpret_cast<const char*>(p + at), k);
            at += k;
            return s;
        }
    };

    struct Entry {
        int kind;   // 0 file, 1 directory, 2 symlink
        std::string name, data;
    };

    std::vector<Entry> entries_of(Input& in, bool zip) {
        std::vector<Entry> out;
        while (in.at < in.n && out.size() < 32) {
            const uint8_t k = in.byte();
            const size_t len = size_t(in.byte()) << (k & 0x30 ? 4 : 0);
            Entry e;
            e.kind = k % 3;
            const std::string id = std::to_string(out.size());
            if (e.kind == 1) {
                e.name = "dir" + id + (zip ? "/" : "");
            } else {
                e.name = (k & 0x80 ? "sub/" : "") + std::string("entry") + id + ".bin";
                e.data = in.take(e.kind == 2 ? std::min<size_t>(len, 100) + 1 : len);
                if (e.kind == 2) {
                    // a link's target: text without NUL
                    std::replace(e.data.begin(), e.data.end(), '\0', 'x');
                }
            }
            out.push_back(std::move(e));
        }
        return out;
    }

    // A file or a directory through the family's operations (DESIGN
    // 1023): add at the call or async_add's task, the data from a buffer
    // of its own size (a slice holding it, for the task); a directory by
    // its name's trailing '/'. True when it took the entry
    template<class W>
    bool through_contract(W& w, const Entry& e, uint8_t how) {
        if (e.kind == 2 || how % 3 == 0) {
            return false;
        }
        const std::string name = e.kind == 1 && e.name.back() != '/' ? e.name + "/" : e.name;
        const sgcl_fuzz::exact whole(e.data);
        if (how % 3 == 1) {
            check(w.add(string(name), whole.bytes()).has_value());
        } else {
            check(w.async_add(string(name), whole.bytes()).wait().has_value());
        }
        check(!w.last_error() && !w.is_closed());
        return true;
    }

    void run_tar(Input& in, Pieces pz, uint8_t flags) {
        auto entries = entries_of(in, false);
        io::buffer b;
        {
            compress::tar::writer w(b);
            size_t i = 0;
            for (auto& e : entries) {
                if (through_contract(w, e, uint8_t(flags >> (i++ % 7)))) {
                    continue;
                }
                compress::tar::entry h;
                h.name = string(e.name);
                if (e.kind == 0) {
                    h.type = compress::tar::kind::file;
                    h.size = e.data.size();
                } else if (e.kind == 1) {
                    h.type = compress::tar::kind::directory;
                } else {
                    h.type = compress::tar::kind::symlink;
                    if (!io::detail::link_stays_inside(e.name, e.data)) {
                        // a target that leaves the directory: refused, as extract
                        // refuses it (audit compress-enc 10); one inside instead
                        io::buffer other;
                        compress::tar::writer refusing(other);
                        compress::tar::entry r = h;
                        r.link_name = string(e.data);
                        auto no = refusing.write_header(r);
                        check(!no && no.error().code() == compress::errc::invalid_argument);
                        e.data = "target";
                    }
                    // a target through another link of the archive is refused
                    // as well (written before it or after it): no '/' in a
                    // target, so that none goes through one
                    std::replace(e.data.begin(), e.data.end(), '/', '_');
                    h.link_name = string(e.data);
                }
                check(w.write_header(h).has_value());
                if (e.kind == 0) {
                    for (size_t k = 0; k < e.data.size();) {
                        const size_t take = std::min(pz.next(), e.data.size() - k);
                        check(w.write(span_of(reinterpret_cast<const uint8_t*>(e.data.data()) + k, take)).has_value());
                        k += take;
                    }
                }
            }
            check((flags & 0x80 ? w.async_close().wait() : w.close()).has_value());
            check(w.is_closed());
        }
        compress::tar::reader r(b);
        for (auto& e : entries) {
            auto h = r.next();
            check(h.has_value() && bool(*h));
            const auto& got = **h;
            std::string name(got.name.as_string_view());
            if (e.kind == 1) {
                check(got.type == compress::tar::kind::directory && (name == e.name || name == e.name + "/"));
                continue;
            }
            check(name == e.name);
            if (e.kind == 2) {
                check(got.type == compress::tar::kind::symlink && std::string(got.link_name.as_string_view()) == e.data);
                continue;
            }
            check(got.type == compress::tar::kind::file && got.size == e.data.size());
            read_back(r, reinterpret_cast<const uint8_t*>(e.data.data()), e.data.size(), pz);
        }
        auto end = r.next();
        check(end.has_value() && !*end);
    }

    void run_zip(Input& in, Pieces pz, uint8_t flags) {
        auto entries = entries_of(in, true);
        io::buffer b;
        {
            compress::zip::writer w(b);
            size_t i = 0;
            for (auto& e : entries) {
                if (e.kind == 2) {
                    e.kind = 0;   // a link: written as a plain file here
                }
                const bool stored = (flags >> (i % 8)) & 1;
                if (through_contract(w, e, uint8_t(flags >> (i++ % 7)) ^ uint8_t(e.data.size()))) {
                    continue;
                }
                if (e.kind == 1) {
                    check(w.create(string(e.name)).has_value());
                } else if (stored && !e.data.empty() && e.data.size() % 2) {
                    const sgcl_fuzz::exact whole(e.data);   // a buffer of the data's own size (tests/fuzz/input.h)
                    check(w.add(string(e.name), whole.bytes()).has_value());
                } else {
                    compress::zip::entry h;
                    h.name = string(e.name);
                    h.method = stored ? compress::zip::method::store : compress::zip::method::deflate;
                    auto out = w.create(h);
                    check(out.has_value());
                    for (size_t k = 0; k < e.data.size();) {
                        const size_t take = std::min(pz.next(), e.data.size() - k);
                        check(out->write(span_of(reinterpret_cast<const uint8_t*>(e.data.data()) + k, take)).has_value());
                        k += take;
                    }
                    check(out->close().has_value());
                }
            }
            check((flags & 0x80 ? w.async_close().wait() : w.close()).has_value());
            check(w.is_closed());
        }
        auto bytes = b.release();
        auto a = compress::zip::archive::from(bytes.as_slice());
        check(a.has_value());
        auto all = a->entries();
        check(all.size() == entries.size());
        for (size_t i = 0; i < entries.size(); ++i) {
            const auto& e = entries[i];
            check(std::string(all[i].name.as_string_view()) == e.name);
            if (e.kind == 1) {
                check(all[i].is_directory());
                continue;
            }
            auto data = a->read(all[i]);
            check(data.has_value() && data->size() == e.data.size() && (e.data.empty() || std::memcmp(data->data(), e.data.data(), e.data.size()) == 0));
        }
    }
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    if (size < 7) {
        return 0;
    }
    const uint8_t format = data[0] % 7;
    const uint8_t lvl = data[1];
    const uint8_t flags = data[2];
    Pieces write_pz, read_pz;
    for (int i = 0; i < 4; ++i) {
        write_pz.size[i] = size_t(data[3 + i]) * 8 + 1;
        read_pz.size[i] = size_t(data[6 - i]) * 8 + 1;
    }
    const uint8_t* p = data + 7;
    const size_t n = size - 7;
    const int level = lvl % 11 == 10 ? compress::level::huffman_only : lvl % 10;

    switch (format) {
    case 0: {
        io::buffer b;
        {
            compress::flate::writer w(b, {.level = level});
            write_all(w, p, n, write_pz, flags);
        }
        zlib_reads(b, -15, {}, p, n);   // before the reader, which takes the buffer's bytes
        compress::flate::reader r(b);
        read_back(r, p, n, read_pz);
        break;
    }
    case 1: {
        io::buffer b;
        compress::gzip::options o;
        o.level = level;
        o.header.name = string("name.txt");
        o.header.comment = string(flags & 1 ? "a comment" : "");
        if (flags & 2) {
            // a name of the data's first bytes, NULs made 'x': UTF-8 reads
            // back as it was written, past ISO 8859-1 too
            std::string name(reinterpret_cast<const char*>(p), std::min<size_t>(n, 1 + lvl % 24));
            std::replace(name.begin(), name.end(), '\0', 'x');
            o.header.name = string(name);
        }
        {
            compress::gzip::writer w(b, o);
            write_all(w, p, n, write_pz, flags);
        }
        zlib_reads(b, 31, {}, p, n);
        compress::gzip::reader r(b);
        if (flags & 2) {
            auto h = r.header();
            check(h.has_value());
            if (utf8::valid(o.header.name.as_string_view())) {
                check(h->name == o.header.name);
            }
        }
        read_back(r, p, n, read_pz);
        break;
    }
    case 2: {
        // a dictionary of the data's first bytes, on both sides
        const size_t dn = (flags & 1) ? std::min<size_t>(n, lvl) : 0;
        io::buffer b;
        compress::zlib::options o;
        o.level = level;
        const sgcl_fuzz::exact dictionary(p, dn);   // the options keep it: a slice with its owner (DESIGN 825, 832)
        o.dictionary = dictionary.bytes();
        {
            compress::zlib::writer w(b, o);
            write_all(w, p, n, write_pz, flags);
        }
        zlib_reads(b, 15, span_of(p, dn), p, n);
        compress::zlib::reader r(b, o);
        read_back(r, p, n, read_pz);
        break;
    }
    case 3: {
        compress::lzma::options o;
        o.level = lvl % 4;
        o.dictionary = uint32_t(4096) << (flags % 5);
        o.lc = (flags >> 3) % 5;
        o.lp = (flags >> 6) % 3;
        o.pb = lvl % 3;
        o.extreme = (lvl & 0x80) != 0;
        io::buffer b;
        {
            compress::lzma::writer w(b, o);
            write_all(w, p, n, write_pz, flags);
        }
        if (o.lc + o.lp <= 4) {
            liblzma_reads(b, true, p, n);   // liblzma takes .lzma only with lc + lp at most 4 (LZMA_LCLP_MAX); the format allows 12
        }
        compress::lzma::reader r(b);
        read_back(r, p, n, read_pz);
        break;
    }
    case 4: {
        compress::xz::options o;
        o.level = lvl % 4;
        o.dictionary = uint32_t(4096) << (flags % 5);
        static constexpr compress::xz::check checks[] = {compress::xz::check::none, compress::xz::check::crc32, compress::xz::check::crc64, compress::xz::check::sha256};
        o.check = checks[(flags >> 3) % 4];
        if (flags & 0x20) {
            o.bcj = compress::xz::filter((lvl >> 4) % 8);
        } else if (flags & 0x40) {
            o.delta = uint16_t((lvl >> 2) % 255 + 1);
        }
        io::buffer b;
        {
            compress::xz::writer w(b, o);
            write_all(w, p, n, write_pz, flags);
        }
        liblzma_reads(b, false, p, n);
        compress::xz::reader r(b);
        read_back(r, p, n, read_pz);
        break;
    }
    case 5: {
        Input in{p, n};
        run_tar(in, write_pz, flags);
        break;
    }
    default: {
        Input in{p, n};
        run_zip(in, write_pz, flags);
        break;
    }
    }
    return 0;
}
