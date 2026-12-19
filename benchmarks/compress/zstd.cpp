//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// compress::zstd against libzstd (when the build found it): one case and one
// variant a run, one line with MB/s of the uncompressed side and the ratio
// of the sizes. Go's standard library has no zstd.
//
//   zstd <case> <sgcl|libzstd> [file [mib]]
//
// A file given with a size in MiB: its first <mib> MiB, the whole file read
// and dropped before the case makes its first managed object, as headers()
// drops all but 8 MiB of the headers: a large block freed before the
// managed heap is made (DESIGN 1643: the heap's tables then took that block
// from the system's allocator and zeroed it whole), on an input that is the
// same in every tree.
//
//   decode-<n>       the library's headers one after another (about 8 MB) as
//                    one frame made by libzstd at level n (by the library
//                    without it), with the content's size and checksum,
//                    decompressed whole into a buffer made by the call, for
//                    both
//   decode-binary    the same at level 3 over a program (file, or this
//                    benchmark's own executable)
//   stream-decode    the level-3 frame through zstd::reader over a reader of
//                    the bytes in memory, read 64 KB at a time, against
//                    ZSTD_decompressStream into 64 KB
//   encode-<n>       the text compressed as one frame at level n (1..22),
//                    the content checksum on for both (zstd's command's
//                    default)
//   encode-f<n>      the same at level -n (zstd --fast=n)
//                    (a file given: its bytes in place of the text, for
//                    every case; our frame of an encode case is read back
//                    by our decoder and by libzstd's before the line is
//                    printed, roundtrip=ok, or the run fails; with it the
//                    frame's sequences and its blocks by type)
//   encode-<n>w<log>, encode-f<n>w<log>
//                    the same with a window of 2^log bytes (10..31) for
//                    both, in place of the level's
//   sizes-<n>, sizes-f<n>
//                    the frame's size at that level with each window of
//                    2^10 to 2^17 bytes and the level's own, one line each
//                    (window_log=0 the level's), no time; ours read back by
//                    both decoders, roundtrip=ok on every line, or the run
//                    fails
//   work-<n>, work-f<n>  (also with w<log>)
//                    fixed work, no time: the input compressed as often as
//                    makes 64 MiB (once at least), the size printed; the
//                    process's cycles and instructions (/usr/bin/time -l)
//                    compare two builds where the load makes a speed
//                    undecided
//   decode-small     1024 frames of 64 bytes of the text each, made at level
//                    3, decompressed one after another (MB/s of the 64 KiB
//                    made, ns a frame); libzstd with one context kept
//   decode-small-sized  the same with limits::max_size the frame's size,
//                    as the Arrow and Avro readers call it (their buffers'
//                    and blocks' declared lengths)
//   decode-first     one such frame: the process's first decompress alone,
//                    us= (the thread's work made by it)
//   train            a dictionary of 110 KB trained on 2000 JSON records of one
//                    shape (zstd::dictionary::train against ZDICT_trainFromBuffer,
//                    what zstd --train runs), ms a training; the ratio printed is
//                    the records compressed one by one with the dictionary at
//                    level 3 by our compressor, the same for both, over their
//                    size
//
// Each case runs for about two seconds after a quarter of a second thrown
// away (the slowest levels: one call at least).
#include <benchmarks/common.h>
#include <sgcl/compress/zstd.h>
#include <sgcl/io/io.h>

#if SGCL_BENCH_ZSTD
#include <zdict.h>
#include <zstd.h>
#endif

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

namespace {
    namespace compress = sgcl::compress;

    std::string slurp(const std::filesystem::path& f) {
        std::ifstream is(f, std::ios::binary);
        std::stringstream ss;
        ss << is.rdbuf();
        return ss.str();
    }

    std::string headers() {
        auto root = std::filesystem::path(__FILE__).parent_path().parent_path().parent_path() / "sgcl";
        std::vector<std::filesystem::path> files;
        for (auto& e : std::filesystem::recursive_directory_iterator(root)) {
            if (e.path().extension() == ".h") {
                files.push_back(e.path());
            }
        }
        std::sort(files.begin(), files.end());
        std::string all;
        for (auto& f : files) {
            all += slurp(f);
        }
        return all.substr(0, size_t(8) << 20);
    }

    sgcl::span<const std::byte> view(const std::string& s) {
        return sgcl::span<const std::byte>(reinterpret_cast<const std::byte*>(s.data()), s.size());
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

#if SGCL_BENCH_ZSTD
    std::string theirs_encode(ZSTD_CCtx* c, const std::string& in, int level, int window_log = 0) {
        ZSTD_CCtx_reset(c, ZSTD_reset_session_and_parameters);
        ZSTD_CCtx_setParameter(c, ZSTD_c_compressionLevel, level);
        ZSTD_CCtx_setParameter(c, ZSTD_c_checksumFlag, 1);
        if (window_log) {
            ZSTD_CCtx_setParameter(c, ZSTD_c_windowLog, window_log);
        }
        std::string out(ZSTD_compressBound(in.size()), 0);
        out.resize(ZSTD_compress2(c, out.data(), out.size(), in.data(), in.size()));
        return out;
    }
#endif

    // A reader over bytes in memory, read from the start again for each run
    struct memory_reader {
        using families = sgcl::families<sgcl::io::family::reader>;   // a stream of io's (DESIGN 763: membership is the line)
        const std::string* data;
        size_t at = 0;

        sgcl::expected<size_t, sgcl::io::error> read(sgcl::span<std::byte> b) {
            const size_t n = std::min(b.size(), data->size() - at);
            sgcl::detail::copy_bytes(b.data(), data->data() + at, n);
            at += n;
            return n;
        }
    };

    volatile size_t sink;

    // The sequences of a frame (RFC 8878: the frame header, then each
    // block's header; a compressed block's literals section header names
    // the section's length, and the sequences section begins with their
    // count, 3.1.1.3.2.1); blocks counted by type. 0 for a frame that does
    // not read so
    struct FrameCount {
        uint64_t sequences = 0, compressed = 0, raw = 0, rle = 0;
    };

    FrameCount count_frame(const uint8_t* p, size_t n) {
        FrameCount c;
        if (n < 6) {
            return c;
        }
        const uint8_t fhd = p[4];
        const bool single = fhd & 0x20;
        const unsigned fcs_flag = fhd >> 6, did_flag = fhd & 3;
        size_t at = 5 + (single ? 0 : 1) + (did_flag == 0 ? 0 : did_flag == 1 ? 1 : did_flag == 2 ? 2 : 4) +
                    (fcs_flag == 0 ? (single ? 1 : 0) : fcs_flag == 1 ? 2 : fcs_flag == 2 ? 4 : 8);
        for (bool last = false; !last && at + 3 <= n;) {
            const uint32_t h = uint32_t(p[at]) | uint32_t(p[at + 1]) << 8 | uint32_t(p[at + 2]) << 16;
            last = h & 1;
            const unsigned type = (h >> 1) & 3;
            const size_t size = h >> 3;
            at += 3;
            if (type == 0) {
                ++c.raw;
                at += size;
                continue;
            }
            if (type == 1) {
                ++c.rle;
                at += 1;
                continue;
            }
            ++c.compressed;
            const uint8_t* b = p + at;
            const unsigned lt = b[0] & 3, sf = (b[0] >> 2) & 3;
            size_t lh, lsize;
            if (lt < 2) {
                lh = sf == 1 ? 2 : sf == 3 ? 3 : 1;
                const size_t regen = lh == 1 ? b[0] >> 3 : lh == 2 ? (b[0] >> 4) + (size_t(b[1]) << 4) : (b[0] >> 4) + (size_t(b[1]) << 4) + (size_t(b[2]) << 12);
                lsize = lt == 0 ? regen : 1;
            } else {
                lh = sf < 2 ? 3 : sf == 2 ? 4 : 5;
                uint64_t v = 0;
                for (size_t i = 0; i < lh; ++i) {
                    v |= uint64_t(b[i]) << (8 * i);
                }
                const unsigned bits = sf < 2 ? 10 : sf == 2 ? 14 : 18;
                lsize = size_t((v >> (4 + bits)) & ((uint64_t(1) << bits) - 1));
            }
            const uint8_t* q = b + lh + lsize;
            c.sequences += q[0] < 128 ? q[0] : q[0] < 255 ? ((q[0] - 128u) << 8) + q[1] : q[1] + (unsigned(q[2]) << 8) + 0x7F00u;
            at += size;
        }
        return c;
    }
}

int main(int argc, char** argv) {
    if (argc < 3) {
        std::fprintf(stderr,
                     "usage: zstd <decode-<n>|decode-binary|decode-small|decode-small-sized|decode-first|stream-decode|encode-<n>[w<log>]|encode-f<n>[w<log>]|"
                     "sizes-<n>|sizes-f<n>> <sgcl|libzstd> [file]\n");
        return 2;
    }
    std::string what = argv[1], variant = argv[2];
#if !SGCL_BENCH_ZSTD
    if (variant == "libzstd") {
        std::fprintf(stderr, "libzstd was not found by the build (SGCL_REFERENCE_ROOT)\n");
        return 2;
    }
#else
    ZSTD_CCtx* cctx = ZSTD_createCCtx();
#endif
    const bool ours = variant == "sgcl";
    if (what == "train") {
        // the records of tests/compress/zstd_train.cpp's shape, made by splitmix64
        std::vector<std::string> recs;
        uint64_t st = 5;
        auto next = [&] {
            st += 0x9E3779B97F4A7C15ull;
            uint64_t z = st;
            z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
            z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
            return z ^ (z >> 31);
        };
        static const char* names[] = {"alice", "bob", "carol", "dave", "erin", "frank", "grace", "heidi"};
        static const char* roles[] = {"reader", "writer", "admin", "guest"};
        for (int i = 0; i < 2000; ++i) {
            recs.push_back("{\"id\":" + std::to_string(i) + ",\"name\":\"" + names[next() % 8] + std::to_string(next() % 10000) + "\",\"email\":\"" +
                           names[next() % 8] + "@example.com\",\"active\":" + (next() % 2 ? "true" : "false") + ",\"role\":\"" + roles[next() % 4] +
                           "\",\"score\":" + std::to_string(next() % 10000) + "}");
        }
        sgcl::vector<sgcl::slice<const std::byte>> samples;
        std::string all;
        std::vector<size_t> sizes;
        size_t raw = 0;
        for (const auto& r : recs) {
            samples.push_back(sgcl::as_bytes(sgcl::string(r).as_slice()));   // a sample keeps its bytes: a string of its own
            all += r;
            sizes.push_back(r.size());
            raw += r.size();
        }
        compress::zstd::dictionary d;
        auto f = [&] {
            if (ours) {
                d = *compress::zstd::dictionary::train(samples, 112640, {.id = 1});
            } else {
#if SGCL_BENCH_ZSTD
                std::string zd(112640, '\0');
                const size_t n = ZDICT_trainFromBuffer(zd.data(), zd.size(), all.data(), sizes.data(), unsigned(sizes.size()));
                zd.resize(n);
                d = compress::zstd::dictionary(sgcl::span<const std::byte>(reinterpret_cast<const std::byte*>(zd.data()), zd.size()));
#endif
            }
        };
        f();
        auto t0 = bench::Clock::now();
        int runs = 0;
        do {
            f();
            ++runs;
        } while (bench::seconds_since(t0) < 2.0);
        const double ms = bench::seconds_since(t0) * 1000 / runs;
        size_t with = 0;
        for (const auto& r : recs) {
            with += compress::zstd::compress(sgcl::span<const std::byte>(reinterpret_cast<const std::byte*>(r.data()), r.size()), {.dictionary = d}).size();
        }
        std::printf("zstd train %s ms/op=%.2f ratio=%.5f\n", variant.c_str(), ms, double(with) / double(raw));
        return 0;
    }
    std::string data = argc > 3 ? slurp(argv[3]) : what == "decode-binary" ? slurp(argv[0]) : headers();
    if (argc > 4) {   // the first <mib> MiB, the rest dropped with the file's block
        data = data.substr(0, size_t(std::strtoul(argv[4], nullptr, 10)) << 20);
    }
    auto report = [&](double mbs, size_t out_size) {
        std::printf("zstd %s %s MB/s=%.2f ratio=%.5f size=%zu input=%zu\n", what.c_str(), variant.c_str(), mbs, double(out_size) / double(data.size()), out_size,
                    data.size());
    };
    if (what == "decode-small" || what == "decode-small-sized" || what == "decode-first") {
        // 1024 frames of 64 bytes of the text each (an Arrow column's buffer,
        // an Avro block of a few records), made at level 3, decompressed one
        // after another into a buffer each call makes; decode-first: the
        // process's first call alone (after the managed heap is made), in
        // microseconds
        const size_t piece = 64, count = what == "decode-first" ? 1 : 1024;
        std::vector<std::string> frames, pieces;
        for (size_t i = 0; i < count; ++i) {
            pieces.push_back(data.substr(i * 4093 % (data.size() - piece), piece));
#if SGCL_BENCH_ZSTD
            frames.push_back(theirs_encode(cctx, pieces.back(), 3));
#else
            auto packed = compress::zstd::compress(view(pieces.back()), {.level = 3});
            frames.emplace_back(reinterpret_cast<const char*>(packed.data()), packed.size());
#endif
        }
#if SGCL_BENCH_ZSTD
        ZSTD_DCtx* dctx = ZSTD_createDCtx();   // one context for every call, as a program keeps one
#endif
        size_t made = 0;
        auto one = [&](const std::string& c) {
            if (ours) {
                compress::limits l;
                if (what == "decode-small-sized") {
                    l.max_size = piece;
                }
                made += compress::zstd::decompress(view(c), l)->size();
            } else {
#if SGCL_BENCH_ZSTD
                std::vector<char> out(piece);   // as the library's: made by the call
                made += ZSTD_decompressDCtx(dctx, out.data(), out.size(), c.data(), c.size());
#endif
            }
        };
        size_t frames_bytes = 0;
        for (auto& c : frames) frames_bytes += c.size();
        if (what == "decode-first") {
            sink = sgcl::vector<std::byte>(16).size();   // the managed heap made first: not the call's
            auto t0 = bench::Clock::now();
            one(frames[0]);
            const double us = bench::seconds_since(t0) * 1e6;
            std::printf("zstd %s %s us=%.2f size=%zu input=%zu\n", what.c_str(), variant.c_str(), us, frames_bytes, piece);
            return made == piece ? 0 : 1;
        }
        auto f = [&] {
            for (auto& c : frames) one(c);
        };
        mb_per_s(f, piece * count, 0.25);
        made = 0;
        const double mbs = mb_per_s(f, piece * count, 2.0);
        std::printf("zstd %s %s MB/s=%.2f ns/frame=%.1f ratio=%.5f size=%zu input=%zu\n", what.c_str(), variant.c_str(), mbs, 1e3 * double(piece) / mbs,
                    double(frames_bytes) / double(piece * count), frames_bytes, piece * count);
        return made % (piece * count) == 0 ? 0 : 1;
    }
    if (what.rfind("decode-", 0) == 0 || what == "stream-decode") {
        const int level = what == "decode-binary" || what == "stream-decode" ? 3 : std::atoi(what.c_str() + 7);
#if SGCL_BENCH_ZSTD
        auto c = theirs_encode(cctx, data, level);
#else
        auto packed = compress::zstd::compress(view(data), {.level = level});
        std::string c(reinterpret_cast<const char*>(packed.data()), packed.size());
#endif
        const bool stream = what == "stream-decode";
        std::vector<std::byte> chunk(size_t(64) << 10);
#if SGCL_BENCH_ZSTD
        ZSTD_DCtx* dctx = ZSTD_createDCtx();
#endif
        auto f = [&] {
            if (ours) {
                if (stream) {
                    compress::zstd::reader r(memory_reader {&c});
                    size_t total = 0;
                    for (;;) {
                        auto n = r.read(sgcl::span<std::byte>(chunk.data(), chunk.size()));
                        if (!n || *n == 0) {
                            break;
                        }
                        total += *n;
                    }
                    sink = total;
                } else {
                    sink = compress::zstd::decompress(view(c))->size();
                }
            } else {
#if SGCL_BENCH_ZSTD
                if (stream) {
                    ZSTD_DCtx_reset(dctx, ZSTD_reset_session_only);
                    ZSTD_inBuffer in {c.data(), c.size(), 0};
                    size_t total = 0;
                    for (;;) {
                        ZSTD_outBuffer o {chunk.data(), chunk.size(), 0};
                        const size_t r = ZSTD_decompressStream(dctx, &o, &in);
                        total += o.pos;
                        if (ZSTD_isError(r) || (r == 0 && in.pos == in.size)) {
                            break;
                        }
                    }
                    sink = total;
                } else {
                    std::vector<char> out(data.size());   // as the library's: made by the call
                    sink = ZSTD_decompressDCtx(dctx, out.data(), out.size(), c.data(), c.size());
                }
#endif
            }
        };
        mb_per_s(f, data.size(), 0.25);
        report(mb_per_s(f, data.size(), 2.0), c.size());
        return sink == data.size() ? 0 : 1;
    }
    // the level of an encode or sizes case, and its window (0: the level's)
    auto level_of = [&](size_t at, uint8_t& window_log) {
        const bool fast = what[at] == 'f';
        const int n = std::atoi(what.c_str() + at + (fast ? 1 : 0));
        const size_t w = what.find('w', at);
        window_log = w == std::string::npos ? 0 : uint8_t(std::atoi(what.c_str() + w + 1));
        return fast ? -n : n;
    };
    // our frame read back by both decoders
    auto round_trips = [&](const sgcl::vector<std::byte>& c) {
        auto back = compress::zstd::decompress(c);
        bool ok = back && back->size() == data.size() && std::equal(back->begin(), back->end(), view(data).begin());
#if SGCL_BENCH_ZSTD
        std::string theirs(data.size(), '\0');
        const size_t r = ZSTD_decompress(theirs.data(), theirs.size(), c.data(), c.size());
        ok = ok && !ZSTD_isError(r) && r == data.size() && theirs == data;
#endif
        return ok;
    };
    if (what.rfind("sizes-", 0) == 0) {
        uint8_t ignored = 0;
        const int level = level_of(6, ignored);
        bool all = true;
        for (uint8_t wl : {uint8_t(10), uint8_t(11), uint8_t(12), uint8_t(13), uint8_t(14), uint8_t(15), uint8_t(16), uint8_t(17), uint8_t(0)}) {
            size_t out_size = 0;
            bool ok = true;
            if (ours) {
                auto c = compress::zstd::compress(view(data), {.level = level, .window_log = wl});
                out_size = c.size();
                ok = round_trips(c);
            } else {
#if SGCL_BENCH_ZSTD
                out_size = theirs_encode(cctx, data, level, wl).size();
#endif
            }
            all = all && ok;
            std::printf("zstd %s %s level=%d window_log=%u size=%zu input=%zu roundtrip=%s\n", what.c_str(), variant.c_str(), level, unsigned(wl), out_size,
                        data.size(), ok ? "ok" : "FAILED");
        }
        return all ? 0 : 1;
    }
    if (what.rfind("work-", 0) == 0) {
        uint8_t window_log = 0;
        const int level = level_of(5, window_log);
        const size_t times = std::max<size_t>(1, (size_t(64) << 20) / std::max<size_t>(1, data.size()));
        size_t out_size = 0;
        for (size_t i = 0; i < times; ++i) {
            if (ours) {
                out_size = compress::zstd::compress(view(data), {.level = level, .window_log = window_log}).size();
            } else {
#if SGCL_BENCH_ZSTD
                out_size = theirs_encode(cctx, data, level, window_log).size();
#endif
            }
        }
        std::printf("zstd %s %s times=%zu size=%zu input=%zu\n", what.c_str(), variant.c_str(), times, out_size, data.size());
        return 0;
    }
    if (what.rfind("encode-", 0) == 0) {
        uint8_t window_log = 0;
        const int level = level_of(7, window_log);
        size_t out_size = 0;
        auto f = [&] {
            if (ours) {
                out_size = compress::zstd::compress(view(data), {.level = level, .window_log = window_log}).size();
            } else {
#if SGCL_BENCH_ZSTD
                out_size = theirs_encode(cctx, data, level, window_log).size();
#endif
            }
        };
        const bool slow = level >= 13 && data.size() > (size_t(1) << 20);
        mb_per_s(f, data.size(), slow ? 0.0 : 0.25);
        report(mb_per_s(f, data.size(), slow ? 0.0 : 2.0), out_size);
        if (ours) {
            // the frame read back by both decoders
            const auto frame = compress::zstd::compress(view(data), {.level = level, .window_log = window_log});
            const bool ok = round_trips(frame);
            const FrameCount k = count_frame(reinterpret_cast<const uint8_t*>(frame.data()), frame.size());
            std::printf("zstd %s roundtrip=%s sequences=%llu blocks=%llu raw=%llu rle=%llu\n", what.c_str(), ok ? "ok" : "FAILED",
                        (unsigned long long)k.sequences, (unsigned long long)k.compressed, (unsigned long long)k.raw, (unsigned long long)k.rle);
            return ok ? 0 : 1;
        }
#if SGCL_BENCH_ZSTD
        // the reference's frame counted the same way
        const auto frame = theirs_encode(cctx, data, level, window_log);
        const FrameCount k = count_frame(reinterpret_cast<const uint8_t*>(frame.data()), frame.size());
        std::printf("zstd %s sequences=%llu blocks=%llu raw=%llu rle=%llu\n", what.c_str(), (unsigned long long)k.sequences,
                    (unsigned long long)k.compressed, (unsigned long long)k.raw, (unsigned long long)k.rle);
#endif
        return 0;
    }
    std::fprintf(stderr, "unknown case %s\n", what.c_str());
    return 2;
}
