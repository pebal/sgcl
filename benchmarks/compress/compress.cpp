//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The compress module against the system's zlib and Go (benchmarks/go/compress,
// the same cases over the same bytes): 8 MB of text made of words drawn by
// splitmix64 from a fixed list, the same in both programs. One case and one
// variant a run; prints one line with MB/s of the uncompressed side.
//
//   compress <case> <sgcl|zlib>
//
//   deflate-<0..9> [path]           the text compressed, raw DEFLATE, at that level;
//                                   with a path, the file's bytes in place of the text
//   deflate-text deflate-short      the text, or its first 256 bytes, given as text (a
//                                   std::string_view) at the default level, 6
//   inflate                         level 6's stream decompressed whole in memory
//                                   (into a buffer made by the call, for both)
//   gunzip-stream                   a gzip stream read through the reader, 64 KB a read
//   inflate-stored                  the text in stored blocks (level 0) decompressed
//                                   whole in memory: the copy of each block into the result
//   gunzip-stream-stored            a gzip stream of stored blocks (level 0) through the
//                                   reader, 64 KB a read
//   zip-open                        an archive of 10 000 small entries opened (its
//                                   central directory read); ms per open
//   tar-make <path>                 writes the archive of the tar cases: 1000 entries
//                                   of 8 KB of the text (benchmarks/compare.sh wraps it
//                                   with the bzip2, zstd and lz4 commands)
//   tar-read <sgcl|stream> <path>   the archive at path (a .tar.bz2, .tar.zst or
//                                   .tar.lz4), held in memory, read entry by entry with
//                                   every entry's data through tar::reader over the
//                                   format's reader (sgcl), or through the format's
//                                   reader alone, no tar (stream: what the tar layer
//                                   adds); MB/s of the tar
//   zip-make <path> <method> [pw]   writes the archive of the zip cases: 64 entries of
//                                   128 KB of the text, of the method (store, deflate,
//                                   bzip2, lzma, zstd, xz), AES-256 with the password pw
//   zip-read sgcl <path> [pw]       every entry of the archive at path, held in memory,
//                                   read whole (archive::read); MB/s of the entries
//   zip-open-file sgcl <path>       zip-open's archive written to path, then opened from
//                                   its io::file (one file kept open; the archive reads it
//                                   through an io::random_source since DESIGN 790); ms per open
//   zip-read-file sgcl <path>       zip-read from the archive's io::file in place of memory:
//                                   every entry read whole through the file; MB/s of the entries
//   zip-add-file-ctext sgcl <path>  zip::writer::add_file(path) of a file of 64 bytes of the text,
//   zip-add-file-kept sgcl <path>   stored, into an io::buffer (a writer made again every 1000
//                                   entries), the path given as C text (a pointer, as a literal
//                                   is taken) or as a string the program keeps (DESIGN 967: the
//                                   path is read as a string_view); ns per add_file
//   archive-add-small sgcl <fmt>    1000 entries of 64 bytes of the text added to an archive of
//                                   the format (zip stored, 7z copy, tar), into an io::buffer, a
//                                   writer made per 1000 (zip and 7z through add, tar through
//                                   write_header and write); ns per entry (DESIGN 1023)
//   archive-add-large sgcl <fmt>    one entry of 64 MiB of the text the same way, each archive
//                                   made in a frame of its own and the dead stack cleared after
//                                   it (collector::clear_stack): a word of the last archive's
//                                   buffer left in a dead frame kept that buffer through the next
//                                   cycle or not as the frames' layout fell, which moved the free
//                                   chunks the collector's trim gives back and the next archive
//                                   takes again from the kernel, so that two builds of the same
//                                   writer code differed by a fifth (DESIGN 1023); the trim's
//                                   timing still puts a tar run in one of two modes (maxrss about
//                                   288 or 354 MB, the second the slower); MB/s
//   zip-read-aes sgcl               a stored AES-256 entry of 64 MiB of the text read through
//                                   archive::reader 64 KB at a time (the reader registered
//                                   with its archive for close(), DESIGN 1023 B2); MB/s
//   zip-from-slice sgcl             zip::archive::from of an archive of one stored 64 MiB
//   zip-from-span sgcl              entry, from a vector<byte> (its slice kept, no copy) or a
//                                   span of a std::vector (copied once); ns per from
//   stream-encode-<format>-<size>   a writer of the format (flate, zlib, gzip, brotli, lz4, snappy,
//   stream-decode-<format>-<size>   zstd, bzip2, lzma, xz, lzw) made per call over an io::buffer,
//                                   the text written in one write and closed, or a reader of the
//                                   format's output read 64 KB at a time to its end; small is 256
//                                   bytes of the text (the cost of making a stream), large 1 MB;
//                                   MB/s of the plain side and ns a stream (DESIGN 872)
//   stream-letgo-<encode|flush|decode>-<format>-<n>
//                                   n streams let go of mid-work (DESIGN 1417): a writer written
//                                   256 KB of the text (flush: and flushed once) and dropped
//                                   unclosed, or a reader of the
//                                   format's output of 1 MB read 64 KB and dropped, over a program's
//                                   sink and source that keep nothing; no collection forced. One
//                                   loop a process: the peak resident memory, the collector's
//                                   cycles and CPU time, the process's CPU time and the wall time
//   stream-closed-<encode|flush|decode>-<format>-<n>
//                                   the same streams closed at the end of their scope (the control)
//   archive-letgo-<kind>-<n>        n archive readers or writers let go of mid-work (DESIGN 1417),
//   archive-closed-<kind>-<n>       or closed (the control): tar-read reads 128 KB of the first of
//                                   4 entries of 256 KB with pax records; tar-write writes 31 entries
//                                   of 8 KB with pax records and half of a 32nd; zip-write adds 32
//                                   deflated entries of 8 KB; 7z-write adds an entry of 4 MiB at the
//                                   default method and level; each into an io::buffer of its own;
//                                   printed as the stream-letgo cases
//
// Each case runs for about two seconds after a quarter of a second thrown away.
#include <benchmarks/common.h>
#include <sgcl/compress/compress.h>
#include <sgcl/core/collector.h>

#include <zlib.h>

#include <sys/resource.h>

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

namespace {
    namespace compress = sgcl::compress;

    uint64_t splitmix(uint64_t& s) {
        uint64_t z = (s += 0x9E3779B97F4A7C15ull);
        z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
        z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
        return z ^ (z >> 31);
    }

    std::string text(size_t n) {
        static const char* words[] = {"the", "of", "and", "a", "to", "in", "is", "you", "that", "it", "he", "was", "for", "on", "are", "as",
                                      "with", "his", "they", "I", "at", "be", "this", "have", "from", "or", "one", "had", "by", "word", "but", "not",
                                      "what", "all", "were", "we", "when", "your", "can", "said", "there", "use", "an", "each", "which", "she", "do", "how",
                                      "collector", "pointer", "compress", "archive", "stream", "window", "symbol", "length", "distance", "block", "table", "entry", "header", "checksum", "data", "value"};
        std::string s;
        uint64_t state = 42;
        while (s.size() < n) {
            uint64_t r = splitmix(state);
            s += words[r % 64];
            s += (r >> 8) % 13 == 0 ? ".\n" : " ";
        }
        s.resize(n);
        return s;
    }

    template<class F>
    double mb_per_s(F&& f, size_t bytes, double seconds) {
        auto t0 = bench::Clock::now();
        uint64_t calls = 0;
        do {
            f();
            ++calls;
        } while (bench::seconds_since(t0) < seconds);
        return double(bytes) * double(calls) / bench::seconds_since(t0) / 1e6;
    }

    std::string z_raw(const std::string& in, int level, int window_bits = -15) {
        z_stream z{};
        deflateInit2(&z, level, Z_DEFLATED, window_bits, 8, Z_DEFAULT_STRATEGY);
        std::string out(deflateBound(&z, uLong(in.size())), 0);
        z.next_in = (Bytef*)in.data();
        z.avail_in = uInt(in.size());
        z.next_out = (Bytef*)out.data();
        z.avail_out = uInt(out.size());
        deflate(&z, Z_FINISH);
        out.resize(z.total_out);
        deflateEnd(&z);
        return out;
    }

    sgcl::span<const std::byte> view(const std::string& s) {
        return sgcl::span<const std::byte>(reinterpret_cast<const std::byte*>(s.data()), s.size());
    }


    // The writer and the reader of a format over an io value, for the
    // stream cases: f(the stream) with the stream on this stack
    template<class F>
    void stream_writer(const std::string& fmt, const sgcl::io::writer& out, F f) {
        if (fmt == "flate") f(compress::flate::writer(out));
        else if (fmt == "zlib") f(compress::zlib::writer(out));
        else if (fmt == "gzip") f(compress::gzip::writer(out));
        else if (fmt == "brotli") f(compress::brotli::writer(out));
        else if (fmt == "lz4") f(compress::lz4::writer(out));
        else if (fmt == "snappy") f(compress::snappy::writer(out));
        else if (fmt == "zstd") f(compress::zstd::writer(out));
        else if (fmt == "bzip2") f(compress::bzip2::writer(out));
        else if (fmt == "lzma") f(compress::lzma::writer(out));
        else if (fmt == "xz") f(compress::xz::writer(out));
        else if (fmt == "lzw") f(compress::lzw::writer(out, compress::lzw::order::lsb, 8));
        else {
            std::fprintf(stderr, "unknown format %s\n", fmt.c_str());
            std::exit(2);
        }
    }

    template<class F>
    void stream_reader(const std::string& fmt, const sgcl::io::reader& in, F f) {
        if (fmt == "flate") f(compress::flate::reader(in));
        else if (fmt == "zlib") f(compress::zlib::reader(in));
        else if (fmt == "gzip") f(compress::gzip::reader(in));
        else if (fmt == "brotli") f(compress::brotli::reader(in));
        else if (fmt == "lz4") f(compress::lz4::reader(in));
        else if (fmt == "snappy") f(compress::snappy::reader(in));
        else if (fmt == "zstd") f(compress::zstd::reader(in));
        else if (fmt == "bzip2") f(compress::bzip2::reader(in));
        else if (fmt == "lzma") f(compress::lzma::reader(in));
        else if (fmt == "xz") f(compress::xz::reader(in));
        else if (fmt == "lzw") f(compress::lzw::reader(in, compress::lzw::order::lsb, 8));
        else {
            std::fprintf(stderr, "unknown format %s\n", fmt.c_str());
            std::exit(2);
        }
    }

    volatile size_t sink;

    // A program's sink that keeps nothing, and a source over a text of the
    // program's with its own position: the let-go loops measure the
    // streams, not what they write into or read from
    struct Discard {
        using families = sgcl::families<sgcl::io::family::writer>;

        sgcl::expected<size_t, sgcl::io::error> write(sgcl::span<const std::byte> b) {
            return b.size();
        }
    };

    struct TextSource {
        using families = sgcl::families<sgcl::io::family::reader>;
        const std::string* text = nullptr;
        size_t at = 0;

        sgcl::expected<size_t, sgcl::io::error> read(sgcl::span<std::byte> b) {
            const size_t k = std::min(b.size(), text->size() - at);
            std::memcpy(b.data(), text->data() + at, k);
            at += k;
            return k;
        }
    };

    // The span form of from, where the tree has it (DESIGN 1023; the base
    // of an A/B has only the slice form)
    template<class A>
    constexpr bool has_span_from = requires(sgcl::span<const std::byte> s) { A::from(s); };

    // One archive of the archive-add cases (n entries: n pieces of 64 bytes
    // of all, or all once), in a frame of its own: no word of its buffer is
    // left in the caller's frame, so the caller may clear the dead stack
    // below it (archive-add-large)
    SGCL_NOINLINE size_t add_archive(const std::string& fmt, const sgcl::vector<sgcl::string>& names, sgcl::span<const std::byte> all, size_t n) {
        auto piece = [&](size_t i) { return n > 1 ? all.subspan(i * 64, 64) : all; };
        sgcl::io::buffer out;
        if (fmt == "zip") {
            compress::zip::options o;
            o.method = compress::zip::method::store;
            compress::zip::writer w(out, o);
            for (size_t i = 0; i < n; ++i) {
                (void)w.add(names[i], piece(i));
            }
            (void)w.close();
        } else if (fmt == "7z") {
            compress::sevenzip::options o;
            o.method = compress::sevenzip::method::copy;
            compress::sevenzip::writer w(out, o);
            for (size_t i = 0; i < n; ++i) {
                (void)w.add(names[i].as_string_view(), piece(i));
            }
            (void)w.close();
        } else {
            compress::tar::writer w(out);
            for (size_t i = 0; i < n; ++i) {
                compress::tar::entry e;
                e.name = names[i];
                e.size = piece(i).size();
                e.mode = sgcl::io::permissions(0644);
                e.modified = sgcl::time::datetime::from_unix(1700000000, sgcl::time::zone::utc());
                (void)w.write_header(e);
                (void)w.write(piece(i));
            }
            (void)w.close();
        }
        return out.size();
    }

    template<class A>
    size_t entries_from_span(const std::vector<std::byte>& plain) {
        if constexpr (has_span_from<A>) {
            return A::from(sgcl::span<const std::byte>(plain.data(), plain.size()))->entries().size();
        } else {
            return 0;
        }
    }
}

int main(int argc, char** argv) {
    if (argc < 3) {
        std::fprintf(stderr, "usage: compress <deflate-0..9 [path]|deflate-text|deflate-short|inflate|inflate-stored|gunzip-stream|gunzip-stream-stored|zip-open> <sgcl|zlib>\n");
        return 2;
    }
    std::string what = argv[1], variant = argv[2];
    auto data = text(size_t(8) << 20);
    auto report = [&](double mbs, size_t out_size) {
        std::printf("compress %s %s MB/s=%.1f ratio=%.4f\n", what.c_str(), variant.c_str(), mbs, out_size ? double(out_size) / double(data.size()) : 0.0);
    };
    if (what == "deflate-text" || what == "deflate-short") {
        // the form of compress for text (a std::string_view: the template the
        // family's mixin carries, DESIGN 650), raw DEFLATE at the default
        // level, over the whole text or its first 256 bytes
        size_t n = what == "deflate-text" ? data.size() : 256;
        std::string_view t(data.data(), n);
        std::string part(t);
        size_t out_size = 0;
        auto f = [&] {
            if (variant == "sgcl") {
                out_size = compress::flate::compress(t).size();
            } else {
                out_size = z_raw(part, 6).size();
            }
        };
        mb_per_s(f, n, 0.25);
        double mbs = mb_per_s(f, n, 2.0);
        std::printf("compress %s %s MB/s=%.1f ratio=%.4f\n", what.c_str(), variant.c_str(), mbs, double(out_size) / double(n));
        return 0;
    }
    if (what.rfind("deflate-", 0) == 0) {
        if (what.size() != 9 || what.back() < '0' || what.back() > '9') {
            std::fprintf(stderr, "unknown case %s\n", what.c_str());
            return 2;
        }
        int level = what.back() - '0';
        if (argc > 3) {
            // the input of the case from a file (one kind of data a run:
            // text, source code, binary, compressed, runs, a small input)
            auto file = sgcl::io::read_file(sgcl::string(argv[3]));
            if (!file) {
                std::fprintf(stderr, "%s: cannot read %s\n", what.c_str(), argv[3]);
                return 2;
            }
            data.assign(reinterpret_cast<const char*>(file->data()), file->size());
        }
        size_t out_size = 0;
        auto f = [&] {
            if (variant == "sgcl") {
                out_size = compress::flate::compress(view(data), {.level = level}).size();
            } else {
                out_size = z_raw(data, level).size();
            }
        };
        mb_per_s(f, data.size(), 0.25);
        report(mb_per_s(f, data.size(), 2.0), out_size);
        return 0;
    }
    if (what == "inflate" || what == "inflate-stored") {
        auto c = z_raw(data, what == "inflate" ? 6 : 0);
        auto f = [&] {
            if (variant == "sgcl") {
                sink = compress::flate::decompress(view(c))->size();
            } else {
                // a buffer of the output made each call, as the library's result is
                std::vector<uint8_t> out(data.size());
                z_stream d{};
                inflateInit2(&d, -15);
                d.next_in = (Bytef*)c.data();
                d.avail_in = uInt(c.size());
                d.next_out = (Bytef*)out.data();
                d.avail_out = uInt(out.size());
                inflate(&d, Z_FINISH);
                sink = d.total_out;
                inflateEnd(&d);
            }
        };
        mb_per_s(f, data.size(), 0.25);
        report(mb_per_s(f, data.size(), 2.0), c.size());
        return 0;
    }
    if (what == "gunzip-stream" || what == "gunzip-stream-stored") {
        std::string c;
        if (what == "gunzip-stream") {
            auto gz = compress::gzip::compress(view(data));
            c.assign(reinterpret_cast<const char*>(gz.data()), gz.size());
        } else {
            c = z_raw(data, 0, 31);   // gzip, stored blocks
        }
        std::vector<std::byte> buf(65536);
        auto f = [&] {
            if (variant == "sgcl") {
                // the compressed bytes read in place, 64 KB a read, as zlib takes them
                size_t at = 0;
                compress::gzip::reader r([&](sgcl::span<std::byte> b) -> size_t {
                    size_t n = std::min({b.size(), c.size() - at, size_t(65536)});
                    std::memcpy(b.data(), c.data() + at, n);
                    at += n;
                    return n;
                });
                size_t total = 0;
                for (;;) {
                    auto n = r.read(sgcl::span<std::byte>(buf.data(), buf.size()));
                    if (!n || *n == 0) break;
                    total += *n;
                }
                sink = total;
            } else {
                z_stream d{};
                inflateInit2(&d, 31);
                d.next_in = (Bytef*)c.data();
                d.avail_in = uInt(c.size());
                size_t total = 0;
                int st;
                do {
                    d.next_out = reinterpret_cast<Bytef*>(buf.data());
                    d.avail_out = uInt(buf.size());
                    st = inflate(&d, Z_NO_FLUSH);
                    total += buf.size() - d.avail_out;
                } while (st == Z_OK);
                inflateEnd(&d);
                sink = total;
            }
        };
        mb_per_s(f, data.size(), 0.25);
        report(mb_per_s(f, data.size(), 2.0), c.size());
        return 0;
    }
    if (what == "zip-open") {
        if (variant != "sgcl") {
            std::fprintf(stderr, "zip-open: sgcl only (zlib has no archive)\n");
            return 2;
        }
        sgcl::io::buffer sinkbuf;
        compress::zip::writer w(sinkbuf);
        for (int i = 0; i < 10000; ++i) {
            (void)w.add(sgcl::string("dir/file-" + std::to_string(i) + ".txt"), view(data.substr(size_t(i) * 7, 64)));
        }
        (void)w.close();
        const sgcl::vector<std::byte> z(sgcl::from_range, sinkbuf.data());
        auto t0 = bench::Clock::now();
        uint64_t opens = 0;
        do {
            sink = compress::zip::archive::from(z.as_slice())->entries().size();
            ++opens;
        } while (bench::seconds_since(t0) < 2.0);
        std::printf("compress zip-open sgcl ms/open=%.3f entries=10000\n", bench::seconds_since(t0) * 1000.0 / double(opens));
        return 0;
    }
    if (what == "zip-add-file-ctext" || what == "zip-add-file-kept") {
        if (variant != "sgcl" || argc < 4) {
            std::fprintf(stderr, "usage: compress %s sgcl <path>\n", what.c_str());
            return 2;
        }
        const sgcl::string kept(argv[3]);
        const char* ctext = argv[3];
        if (!sgcl::io::write_file(kept, view(data.substr(0, 64)))) {
            std::fprintf(stderr, "%s: cannot write %s\n", what.c_str(), argv[3]);
            return 1;
        }
        const bool by_ctext = what == "zip-add-file-ctext";
        compress::zip::options o;
        o.method = compress::zip::method::store;
        uint64_t adds = 0;
        auto f = [&] {
            sgcl::io::buffer out;
            compress::zip::writer w(out, o);
            for (int i = 0; i < 1000; ++i) {
                auto r = by_ctext ? w.add_file(ctext) : w.add_file(kept);
                if (!r) {
                    std::fprintf(stderr, "%s: %s\n", what.c_str(), std::string(r.error().message().as_string_view()).c_str());
                    std::exit(1);
                }
            }
            (void)w.close();
            sink = out.data().size();
            adds += 1000;
        };
        auto t0 = bench::Clock::now();
        do {
            f();
        } while (bench::seconds_since(t0) < 0.1);
        adds = 0;
        t0 = bench::Clock::now();
        do {
            f();
        } while (bench::seconds_since(t0) < 0.5);
        const double ns = bench::seconds_since(t0) * 1e9 / double(adds);
        (void)sgcl::io::remove(kept);
        std::printf("compress %s sgcl ns/op=%.1f\n", what.c_str(), ns);
        return 0;
    }
    if (what == "archive-add-small" || what == "archive-add-large") {
        if (variant != "sgcl" || argc < 4) {
            std::fprintf(stderr, "usage: compress %s sgcl <zip|7z|tar>\n", what.c_str());
            return 2;
        }
        const std::string fmt = argv[3];
        if (fmt != "zip" && fmt != "7z" && fmt != "tar") {
            std::fprintf(stderr, "%s: unknown format %s\n", what.c_str(), fmt.c_str());
            return 2;
        }
        const bool small = what == "archive-add-small";
        std::string big;
        if (!small) {
            big.reserve(size_t(64) << 20);
            while (big.size() < (size_t(64) << 20)) {
                big += data;
            }
            big.resize(size_t(64) << 20);
        }
        sgcl::vector<sgcl::string> names;   // managed: a tracked word never lies in a std container (RULES 3.1)
        for (int i = 0; i < 1000; ++i) {
            names.push_back(sgcl::string("dir/file-" + std::to_string(i) + ".txt"));
        }
        const size_t n = small ? 1000 : 1;
        auto f = [&] {
            sink = add_archive(fmt, names, small ? view(data) : view(big), n);
            if (!small) {
                sgcl::collector::clear_stack();
            }
        };
        auto t0 = bench::Clock::now();
        do {
            f();
        } while (bench::seconds_since(t0) < 0.1);
        uint64_t calls = 0;
        const auto s0 = sgcl::collector::get_statistics();
        t0 = bench::Clock::now();
        do {
            f();
            ++calls;
        } while (bench::seconds_since(t0) < 0.5);
        const double s = bench::seconds_since(t0);
        const auto s1 = sgcl::collector::get_statistics();
        // the collector's cycles and CPU time over the measured stretch (DESIGN 1417)
        if (small) {
            std::printf("compress %s-%s sgcl ns/op=%.1f cycles=%zu gc_cpu_s=%.3f\n", what.c_str(), fmt.c_str(), s * 1e9 / double(calls * n),
                        s1.cycles - s0.cycles, s1.cpu_seconds - s0.cpu_seconds);
        } else {
            std::printf("compress %s-%s sgcl MB/s=%.1f cycles=%zu gc_cpu_s=%.3f calls=%llu\n", what.c_str(), fmt.c_str(),
                        double(big.size()) * double(calls) / s / 1e6, s1.cycles - s0.cycles, s1.cpu_seconds - s0.cpu_seconds,
                        static_cast<unsigned long long>(calls));
        }
        return 0;
    }
    if (what == "zip-read-aes") {
        if (variant != "sgcl") {
            std::fprintf(stderr, "zip-read-aes: sgcl only (Go's archive/zip reads no AES)\n");
            return 2;
        }
        std::string big;
        while (big.size() < (size_t(64) << 20)) {
            big += data;
        }
        big.resize(size_t(64) << 20);
        compress::zip::options o;
        o.method = compress::zip::method::store;
        o.password = sgcl::crypto::secret_text(std::string_view("pw"));
        sgcl::io::buffer out;
        {
            compress::zip::writer w(out, o);
            (void)w.add(sgcl::string("big.bin"), view(big));
            (void)w.close();
        }
        const sgcl::vector<std::byte> z(sgcl::from_range, out.data());
        compress::zip::options ro;
        ro.password = sgcl::crypto::secret_text(std::string_view("pw"));
        auto a = compress::zip::archive::from(z.as_slice(), ro);
        if (!a) {
            std::fprintf(stderr, "zip-read-aes: %s\n", std::string(a.error().message().as_string_view()).c_str());
            return 1;
        }
        std::vector<std::byte> b(65536);
        auto f = [&] {
            auto r = a->reader(a->entries()[0]);
            size_t got = 0;
            for (;;) {
                auto k = r->read(sgcl::span<std::byte>(b.data(), b.size()));
                if (!k || *k == 0) {
                    break;
                }
                got += *k;
            }
            sink = got;
        };
        mb_per_s(f, big.size(), 0.25);
        std::printf("compress zip-read-aes sgcl MB/s=%.1f\n", mb_per_s(f, big.size(), 1.0));
        return 0;
    }
    if (what == "zip-from-slice" || what == "zip-from-span") {
        if (variant != "sgcl") {
            std::fprintf(stderr, "%s: sgcl only\n", what.c_str());
            return 2;
        }
        std::string big;
        while (big.size() < (size_t(64) << 20)) {
            big += data;
        }
        big.resize(size_t(64) << 20);
        compress::zip::options o;
        o.method = compress::zip::method::store;
        sgcl::io::buffer out;
        {
            compress::zip::writer w(out, o);
            (void)w.add(sgcl::string("big.bin"), view(big));
            (void)w.close();
        }
        const sgcl::vector<std::byte> kept(sgcl::from_range, out.data());
        const std::vector<std::byte> plain(out.data().begin(), out.data().end());
        if (what == "zip-from-span" && !has_span_from<compress::zip::archive>) {
            std::fprintf(stderr, "zip-from-span: no span form in this tree\n");
            return 2;
        }
        auto f = [&] {
            sink = what == "zip-from-slice" ? compress::zip::archive::from(kept.as_slice())->entries().size() : entries_from_span<compress::zip::archive>(plain);
        };
        auto t0 = bench::Clock::now();
        do {
            f();
        } while (bench::seconds_since(t0) < 0.1);
        uint64_t calls = 0;
        t0 = bench::Clock::now();
        do {
            f();
            ++calls;
        } while (bench::seconds_since(t0) < 0.5);
        std::printf("compress %s sgcl ns/op=%.1f\n", what.c_str(), bench::seconds_since(t0) * 1e9 / double(calls));
        return 0;
    }
    if (what == "zip-make") {
        if (argc < 4) {
            std::fprintf(stderr, "usage: compress zip-make <path> <method> [password]\n");
            return 2;
        }
        std::string m = argv[3];
        compress::zip::options o;
        o.method = m == "store" ? compress::zip::method::store : m == "bzip2" ? compress::zip::method::bzip2 : m == "lzma" ? compress::zip::method::lzma
                 : m == "zstd" ? compress::zip::method::zstd : m == "xz" ? compress::zip::method::xz : compress::zip::method::deflate;
        if (argc > 4) {
            o.password = sgcl::crypto::secret_text(std::string_view(argv[4]));
        }
        sgcl::io::buffer out;
        compress::zip::writer w(out, o);
        for (int i = 0; i < 64; ++i) {
            (void)w.add(sgcl::string("dir/file-" + std::to_string(i) + ".txt"), view(data.substr(size_t(i) * 131072, 131072)));
        }
        (void)w.close();
        (void)sgcl::io::write_file(sgcl::string(variant), out.data());
        return 0;
    }
    if (what == "zip-read") {
        if (argc < 4) {
            std::fprintf(stderr, "usage: compress zip-read sgcl <path> [password]\n");
            return 2;
        }
        auto file = sgcl::io::read_file(sgcl::string(argv[3]));
        if (!file) {
            std::fprintf(stderr, "zip-read: cannot read %s\n", argv[3]);
            return 1;
        }
        compress::zip::options o;
        if (argc > 4) {
            o.password = sgcl::crypto::secret_text(std::string_view(argv[4]));
        }
        auto a = compress::zip::archive::from(*file, o);
        if (!a) {
            std::fprintf(stderr, "zip-read: %s\n", std::string(a.error().message().as_string_view()).c_str());
            return 1;
        }
        size_t total = 0;
        for (const auto& e : a->entries()) {
            total += size_t(e.size);
        }
        auto f = [&] {
            size_t got = 0;
            for (const auto& e : a->entries()) {
                got += a->read(e)->size();
            }
            sink = got;
        };
        mb_per_s(f, total, 0.25);
        double mbs = mb_per_s(f, total, 2.0);
        std::printf("compress zip-read sgcl MB/s=%.1f ratio=%.4f\n", mbs, double(file->size()) / double(total));
        return 0;
    }
    if (what == "tar-make") {
        auto f = sgcl::io::create(sgcl::string(variant));
        if (!f) {
            std::fprintf(stderr, "tar-make: cannot create %s\n", variant.c_str());
            return 1;
        }
        compress::tar::writer w(*f);
        for (int i = 0; i < 1000; ++i) {
            compress::tar::entry e;
            e.name = sgcl::string("dir/file-" + std::to_string(i) + ".txt");
            e.size = 8192;
            e.mode = sgcl::io::permissions(0644);
            e.modified = sgcl::time::datetime::from_unix(1700000000, sgcl::time::zone::utc());
            (void)w.write_header(e);
            (void)w.write(view(data.substr(size_t(i) * 8192, 8192)));
        }
        (void)w.close();
        (void)f->close();
        return 0;
    }
    if (what == "tar-read") {
        if (argc < 4) {
            std::fprintf(stderr, "usage: compress tar-read <sgcl|stream> <path>\n");
            return 2;
        }
        std::string path = argv[3];
        auto bytes_read = sgcl::io::read_file(sgcl::string(path));
        if (!bytes_read) {
            std::fprintf(stderr, "tar-read: cannot read %s\n", path.c_str());
            return 1;
        }
        std::string c(reinterpret_cast<const char*>(bytes_read->data()), bytes_read->size());
        auto ends = [&](const char* x) { return path.size() >= std::strlen(x) && path.compare(path.size() - std::strlen(x), std::string::npos, x) == 0; };
        std::vector<std::byte> buf(65536);
        size_t tar_size = 0;
        auto f = [&] {
            size_t at = 0;
            const sgcl::io::reader source([&](sgcl::span<std::byte> b) -> size_t {   // a callable kept by the value (an lvalue lambda is refused, DESIGN 763)
                size_t n = std::min({b.size(), c.size() - at, size_t(65536)});
                std::memcpy(b.data(), c.data() + at, n);
                at += n;
                return n;
            });
            sgcl::io::reader input;
            if (ends(".bz2")) {
                input = compress::bzip2::reader(source);
            } else if (ends(".zst")) {
                input = compress::zstd::reader(source);
            } else {
                input = compress::lz4::reader(source);
            }
            size_t total = 0;
            if (variant == "stream") {
                for (;;) {
                    auto n = input.read(sgcl::span<std::byte>(buf.data(), buf.size()));
                    if (!n || *n == 0) break;
                    total += *n;
                }
            } else {
                compress::tar::reader r(input);
                for (;;) {
                    auto e = r.next();
                    if (!e || !*e) break;
                    total += 512;
                    for (;;) {
                        auto n = r.read(sgcl::span<std::byte>(buf.data(), buf.size()));
                        if (!n || *n == 0) break;
                        total += *n;
                    }
                }
            }
            sink = total;
            tar_size = total;
        };
        f();
        size_t uncompressed = 0;
        {
            size_t at = 0;
            const sgcl::io::reader source([&](sgcl::span<std::byte> b) -> size_t {   // a callable kept by the value (an lvalue lambda is refused, DESIGN 763)
                size_t n = std::min({b.size(), c.size() - at, size_t(65536)});
                std::memcpy(b.data(), c.data() + at, n);
                at += n;
                return n;
            });
            sgcl::io::reader whole = ends(".bz2") ? sgcl::io::reader(compress::bzip2::reader(source))
                                   : ends(".zst") ? sgcl::io::reader(compress::zstd::reader(source))
                                                  : sgcl::io::reader(compress::lz4::reader(source));
            uncompressed = whole.read_all()->size();
        }
        (void)tar_size;
        mb_per_s(f, uncompressed, 0.25);
        double mbs = mb_per_s(f, uncompressed, 2.0);
        std::printf("compress tar-read %s MB/s=%.1f ratio=%.4f\n", variant.c_str(), mbs, double(c.size()) / double(uncompressed));
        return 0;
    }
    if (what == "zip-open-file" || what == "zip-read-file") {
        if (argc < 4) {
            std::fprintf(stderr, "usage: compress %s sgcl <path>\n", what.c_str());
            return 2;
        }
        const sgcl::string path(argv[3]);
        if (what == "zip-open-file") {
            sgcl::io::buffer sinkbuf;
            compress::zip::writer w(sinkbuf);
            for (int i = 0; i < 10000; ++i) {
                (void)w.add(sgcl::string("dir/file-" + std::to_string(i) + ".txt"), view(data.substr(size_t(i) * 7, 64)));
            }
            (void)w.close();
            (void)sgcl::io::write_file(path, sinkbuf.data());
        }
        auto file = sgcl::io::open(path);
        if (!file) {
            std::fprintf(stderr, "%s: cannot open %s\n", what.c_str(), argv[3]);
            return 1;
        }
        auto a = compress::zip::archive::open(*file);
        if (!a) {
            std::fprintf(stderr, "%s: %s\n", what.c_str(), std::string(a.error().message().as_string_view()).c_str());
            return 1;
        }
        if (what == "zip-open-file") {
            auto t0 = bench::Clock::now();
            uint64_t opens = 0;
            do {
                sink = compress::zip::archive::open(*file)->entries().size();
                ++opens;
            } while (bench::seconds_since(t0) < 2.0);
            std::printf("compress zip-open-file sgcl ms/open=%.3f entries=%zu\n", bench::seconds_since(t0) * 1000.0 / double(opens), a->entries().size());
            (void)file->close();
            return 0;
        }
        size_t total = 0;
        for (const auto& e : a->entries()) {
            total += size_t(e.size);
        }
        auto f = [&] {
            size_t got = 0;
            for (const auto& e : a->entries()) {
                got += a->read(e)->size();
            }
            sink = got;
        };
        mb_per_s(f, total, 0.25);
        double mbs = mb_per_s(f, total, 2.0);
        std::printf("compress zip-read-file sgcl MB/s=%.1f ratio=%.4f\n", mbs, double(*file->size()) / double(total));
        (void)file->close();
        return 0;
    }
    // The streams as handles (DESIGN 872): a writer or a reader made per
    // call over an io::buffer, at both ends of the input range — small, 256
    // bytes of the text (the cost of making a stream, its first block and
    // its close) and large, 1 MB. stream-encode-<format>-<size>: the writer
    // written in one write and closed; stream-decode-<format>-<size>: the
    // reader of the format's one-shot output read 64 KB at a time to its
    // end. Formats: flate, zlib, gzip, brotli, lz4, snappy, zstd, bzip2,
    // lzma, xz, lzw. Prints MB/s of the plain side and ns a stream.
    if (what.rfind("stream-encode-", 0) == 0 || what.rfind("stream-decode-", 0) == 0) {
        if (variant != "sgcl") {
            std::fprintf(stderr, "%s: the variant is sgcl\n", what.c_str());
            return 2;
        }
        const bool encode = what[7] == 'e';
        const std::string rest = what.substr(14);
        const size_t dash = rest.rfind('-');
        if (dash == std::string::npos) {
            std::fprintf(stderr, "unknown case %s\n", what.c_str());
            return 2;
        }
        const std::string fmt = rest.substr(0, dash), size = rest.substr(dash + 1);
        const size_t n = size == "small" ? 256 : size == "large" ? size_t(1) << 20 : 0;
        if (n == 0) {
            std::fprintf(stderr, "unknown case %s (small or large)\n", what.c_str());
            return 2;
        }
        const std::string plain = data.substr(0, n);
        std::string packed;
        {
            sgcl::io::buffer out;
            stream_writer(fmt, sgcl::io::writer(out), [&](auto w) {
                (void)w.write(view(plain));
                (void)w.close();
            });
            auto d = out.data();
            packed.assign(reinterpret_cast<const char*>(d.data()), d.size());
        }
        std::vector<std::byte> buf(65536);
        auto f = [&] {
            if (encode) {
                sgcl::io::buffer out;
                stream_writer(fmt, sgcl::io::writer(out), [&](auto w) {
                    (void)w.write(view(plain));
                    (void)w.close();
                });
                sink = out.data().size();
            } else {
                sgcl::io::buffer in(view(packed));
                stream_reader(fmt, sgcl::io::reader(in), [&](auto r) {
                    size_t total = 0;
                    for (;;) {
                        auto k = r.read(sgcl::span<std::byte>(buf.data(), buf.size()));
                        if (!k || *k == 0) break;
                        total += *k;
                    }
                    if (total != n) {
                        std::fprintf(stderr, "%s: %zu bytes decoded of %zu\n", what.c_str(), total, n);
                        std::exit(1);
                    }
                    sink = total;
                });
            }
        };
        mb_per_s(f, n, 0.25);
        double mbs = mb_per_s(f, n, 2.0);
        std::printf("compress %s sgcl MB/s=%.1f ratio=%.4f ns/op=%.0f\n", what.c_str(), mbs, double(packed.size()) / double(n), double(n) * 1000.0 / mbs);
        return 0;
    }
    if (what.rfind("stream-letgo-", 0) == 0 || what.rfind("stream-closed-", 0) == 0) {
        const bool closed = what[7] == 'c';
        if (variant != "sgcl") {
            std::fprintf(stderr, "%s: the variant is sgcl\n", what.c_str());
            return 2;
        }
        const std::string rest = what.substr(closed ? 14 : 13);
        const size_t d1 = rest.find('-'), d2 = rest.rfind('-');
        if (d1 == std::string::npos || d2 == d1) {
            std::fprintf(stderr, "unknown case %s\n", what.c_str());
            return 2;
        }
        const std::string dir = rest.substr(0, d1), fmt = rest.substr(d1 + 1, d2 - d1 - 1);
        const size_t n = size_t(std::strtoull(rest.c_str() + d2 + 1, nullptr, 10));
        if ((dir != "encode" && dir != "flush" && dir != "decode") || n == 0) {
            std::fprintf(stderr, "unknown case %s (encode, flush or decode, a count)\n", what.c_str());
            return 2;
        }
        const std::string plain = data.substr(0, size_t(256) << 10);
        std::string packed;
        if (dir == "decode") {
            sgcl::io::buffer out;
            stream_writer(fmt, sgcl::io::writer(out), [&](auto w) {
                (void)w.write(view(data.substr(0, size_t(1) << 20)));
                (void)w.close();
            });
            auto d = out.data();
            packed.assign(reinterpret_cast<const char*>(d.data()), d.size());
        }
        const sgcl::io::writer discard(sgcl::make_tracked<Discard>());
        std::vector<std::byte> buf(size_t(64) << 10);
        const auto s0 = sgcl::collector::get_statistics();
        const auto t0 = std::chrono::steady_clock::now();
        for (size_t i = 0; i < n; ++i) {
            if (dir != "decode") {
                stream_writer(fmt, discard, [&](auto w) {
                    (void)w.write(view(plain));
                    if constexpr (requires { w.flush(); }) {   // lzma, xz and lzw have none: flush is encode there
                        if (dir == "flush") {
                            (void)w.flush();
                        }
                    }
                    if (closed) {
                        (void)w.close();
                    }
                });
            } else {
                sgcl::tracked_ptr<TextSource> src = sgcl::make_tracked<TextSource>();
                src->text = &packed;
                stream_reader(fmt, sgcl::io::reader(src), [&](auto r) {
                    auto k = r.read_full(sgcl::span<std::byte>(buf.data(), buf.size()));
                    if (!k) {
                        std::fprintf(stderr, "%s: a read failed\n", what.c_str());
                        std::exit(1);
                    }
                    if (closed) {
                        (void)r.close();
                    }
                });
            }
        }
        const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        const auto s1 = sgcl::collector::get_statistics();
        rusage ru{};
        getrusage(RUSAGE_SELF, &ru);
        const double cpu = double(ru.ru_utime.tv_sec + ru.ru_stime.tv_sec) + double(ru.ru_utime.tv_usec + ru.ru_stime.tv_usec) / 1e6;
#if defined(__APPLE__)
        const double maxrss_mb = double(ru.ru_maxrss) / (1024.0 * 1024.0);   // bytes on macOS
#else
        const double maxrss_mb = double(ru.ru_maxrss) / 1024.0;              // kilobytes on Linux
#endif
        std::printf("compress %s sgcl ms=%.1f maxrss_mb=%.1f cycles=%zu gc_cpu_s=%.3f cpu_s=%.3f\n", what.c_str(), ms, maxrss_mb, s1.cycles - s0.cycles,
                    s1.cpu_seconds - s0.cpu_seconds, cpu);
        return 0;
    }
    if (what.rfind("archive-letgo-", 0) == 0 || what.rfind("archive-closed-", 0) == 0) {
        const bool closed = what[8] == 'c';
        if (variant != "sgcl") {
            std::fprintf(stderr, "%s: the variant is sgcl\n", what.c_str());
            return 2;
        }
        const std::string rest = what.substr(closed ? 15 : 14);
        const size_t d = rest.rfind('-');
        const std::string kind = d == std::string::npos ? rest : rest.substr(0, d);
        const size_t n = d == std::string::npos ? 0 : size_t(std::strtoull(rest.c_str() + d + 1, nullptr, 10));
        if ((kind != "tar-read" && kind != "tar-write" && kind != "zip-write" && kind != "7z-write") || n == 0) {
            std::fprintf(stderr, "unknown case %s (tar-read, tar-write, zip-write or 7z-write, a count)\n", what.c_str());
            return 2;
        }
        const auto when = sgcl::time::datetime::from_unix(1700000000, sgcl::time::zone::utc());
        auto tar_entry = [&](size_t i, size_t size) {
            compress::tar::entry e;
            // a name past 100 bytes: each entry brings a pax record
            e.name = sgcl::string("dir/" + std::string(120, 'n') + "-" + std::to_string(i) + ".txt");
            e.size = size;
            e.mode = sgcl::io::permissions(0644);
            e.modified = when;
            return e;
        };
        // tar-read reads an archive of 4 entries of 256 KB, each with a pax record
        std::string packed;
        if (kind == "tar-read") {
            sgcl::io::buffer out;
            compress::tar::writer w(out);
            for (size_t i = 0; i < 4; ++i) {
                (void)w.write_header(tar_entry(i, size_t(256) << 10));
                (void)w.write(view(data.substr(i << 18, size_t(256) << 10)));
            }
            (void)w.close();
            auto b = out.data();
            packed.assign(reinterpret_cast<const char*>(b.data()), b.size());
        }
        std::vector<std::byte> buf(size_t(64) << 10);
        const auto s0 = sgcl::collector::get_statistics();
        const auto t0 = std::chrono::steady_clock::now();
        for (size_t i = 0; i < n; ++i) {
            if (kind == "tar-read") {
                // the first entry read halfway, 128 KB
                sgcl::tracked_ptr<TextSource> src = sgcl::make_tracked<TextSource>();
                src->text = &packed;
                compress::tar::reader r{sgcl::io::reader(src)};
                auto e = r.next();
                if (!e || !*e) {
                    std::fprintf(stderr, "%s: no entry\n", what.c_str());
                    return 1;
                }
                (void)r.read_full(sgcl::span<std::byte>(buf.data(), buf.size()));
                (void)r.read_full(sgcl::span<std::byte>(buf.data(), buf.size()));
                if (closed) {
                    (void)r.close();
                }
            } else if (kind == "tar-write") {
                // 31 entries of 8 KB and the 32nd written halfway
                sgcl::io::buffer out;
                compress::tar::writer w(out);
                for (size_t k = 0; k < 32; ++k) {
                    (void)w.write_header(tar_entry(k, 8192));
                    (void)w.write(view(data.substr(k * 8192, k == 31 ? 4096 : 8192)));
                }
                if (closed) {
                    (void)w.close();
                }
            } else if (kind == "zip-write") {
                // 32 deflated entries of 8 KB at the default level
                sgcl::io::buffer out;
                compress::zip::writer w(out);
                for (size_t k = 0; k < 32; ++k) {
                    (void)w.add(sgcl::string("dir/file-" + std::to_string(k) + ".txt"), view(data.substr(k * 8192, 8192)));
                }
                if (closed) {
                    (void)w.close();
                }
            } else {
                // one entry of 4 MiB of the text at the default method and level
                sgcl::io::buffer out;
                compress::sevenzip::writer w(out);
                (void)w.add("text.txt", view(data.substr(0, size_t(4) << 20)));
                if (closed) {
                    (void)w.close();
                }
            }
        }
        const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        const auto s1 = sgcl::collector::get_statistics();
        rusage ru{};
        getrusage(RUSAGE_SELF, &ru);
        const double cpu = double(ru.ru_utime.tv_sec + ru.ru_stime.tv_sec) + double(ru.ru_utime.tv_usec + ru.ru_stime.tv_usec) / 1e6;
#if defined(__APPLE__)
        const double maxrss_mb = double(ru.ru_maxrss) / (1024.0 * 1024.0);   // bytes on macOS
#else
        const double maxrss_mb = double(ru.ru_maxrss) / 1024.0;              // kilobytes on Linux
#endif
        std::printf("compress %s sgcl ms=%.1f maxrss_mb=%.1f cycles=%zu gc_cpu_s=%.3f cpu_s=%.3f\n", what.c_str(), ms, maxrss_mb, s1.cycles - s0.cycles,
                    s1.cpu_seconds - s0.cpu_seconds, cpu);
        return 0;
    }
    std::fprintf(stderr, "unknown case %s\n", what.c_str());
    return 2;
}
