//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The hash module: what a checksum of a buffer costs, one algorithm and one
// length a run (benchmarks/go/hash has the Go side, the same cases over the
// same bytes). Prints one line: ns per call and GB/s.
//
//   hash <case> <sgcl|xxhash> [length=1024]
//
//   crc32 crc32c crc64 crc64_iso   the CRCs, the path the build has (on arm64
//                                  folding by PMULL, the CRC-32 instructions
//                                  under 128 bytes)
//   crc32-portable crc64-portable  slicing by eight, the path x86 takes today:
//                                  the same build, the other road
//   adler32                        the block loop the compiler vectorizes
//   fnv32 fnv32a fnv64 fnv64a fnv128 fnv128a
//   xxh3_64 xxh3_128               XXH3, seed 0 (the default secret)
//   xxh3_64-seeded                 XXH3 with a seed: past 240 bytes the
//                                  seed's secret is made in each call
//   xxh32 xxh64                    XXH32 and XXH64, seed 0; the variant xxhash
//                                  is libxxhash's XXH32 and XXH64 (and XXH3_64bits
//                                  for xxh3_64) when the build found it
//                                  (SGCL_BENCH_XXHASH): Go's standard library
//                                  has neither
//   maphash                        the process's seed (its secret made once)
//   siphash                        SipHash-2-4, a fixed key
//   string-hash                    the core's keyed hash of a string's bytes
//                                  (core/detail/hash_bytes.h), for comparing
//                                  with maphash: not a hasher, one call
//   murmur3_32 murmur3_128         MurmurHash3 x86_32 and x64_128, seed 0 (no
//                                  Go side; libavutil's x64_128 measured in a
//                                  scratch program)
//   crc-modbus crc-mpeg2           hash::crc of CRC-16/MODBUS and CRC-32/MPEG-2:
//                                  a table of 256 the compiler made
//   crc-autosar crc-nvme           hash::crc of CRC-32/AUTOSAR and CRC-64/NVME,
//                                  reflected: crc32's and crc64's engine (Go:
//                                  crc32.MakeTable and crc64.MakeTable of the
//                                  same polynomials)
//   crc-own                        hash::crc of a model of the program's own
//                                  (CRC-16/ARC's parameters, no catalogue):
//                                  the table of 16
//   jump                           hash::jump of the data's first word, 1000
//                                  buckets (Go: the paper's code); length ignored
//   combine                        crc32::combine over a second piece of
//                                  `length` bytes: one multiplication modulo P
//                                  per set bit of the length
//   crc32-copy                     crc32's copy_from over a stream of the
//                                  `length` bytes (a reader of the program's
//                                  own, made per call): the provider's reads
//                                  into its block on the stack, 32 KB a read
//                                  (Go: io.Copy into crc32.NewIEEE() from a
//                                  bytes.Reader whose WriteTo is hidden, so
//                                  that Go reads in its 32 KB too)
//   ring-build rendezvous-build    `length` nodes "node-<i>" added one by one
//                                  to a new ring (160 replicas) or rendezvous:
//                                  ns per add (no Go side: Go's standard
//                                  library has neither)
//   ring-pick rendezvous-pick      pick of a key among `length` nodes: ns per
//                                  pick
//   ring-churn rendezvous-churn    a node added to the `length` and removed
//                                  again: ns per pair
//
// A call is `type::of(data)` over `length` bytes of splitmix64 output, the
// calls independent of each other (the result summed into a sink, the
// pointer read through a volatile so that nothing is hoisted), as Go's
// testing.B loop has them. The loop runs for about two seconds after a
// quarter of a second that is thrown away; the first case in a process
// reads high, so a process runs one case.
#include <benchmarks/common.h>
#include <sgcl/hash/hash.h>
#include <sgcl/io/stream.h>

#if SGCL_BENCH_XXHASH
#include <xxhash.h>
#endif

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

namespace {
    volatile uint64_t sink;

    uint64_t fold(uint32_t v) { return v; }
    uint64_t fold(uint64_t v) { return v; }
    uint64_t fold(const sgcl::array<sgcl::byte, 16>& d) { return uint64_t(d[0]) ^ uint64_t(d[15]) << 8; }

    sgcl::array<sgcl::byte, 16> sip_key() {
        sgcl::array<sgcl::byte, 16> k;
        for (size_t i = 0; i < 16; ++i) {
            k[i] = sgcl::byte(i);
        }
        return k;
    }

    // The bytes of a buffer as a stream, read by the span form
    struct BytesReader {
        using families = sgcl::families<sgcl::io::family::reader>;

        const unsigned char* data;
        size_t size;
        size_t pos = 0;

        sgcl::expected<size_t, sgcl::io::error> read(sgcl::span<sgcl::byte> out) {
            size_t k = std::min(out.size(), size - pos);
            std::memcpy(out.data(), data + pos, k);
            pos += k;
            return k;
        }
    };

    std::vector<unsigned char> random_bytes(size_t n) {
        std::vector<unsigned char> b(n + 8);
        uint64_t s = 1;
        for (size_t i = 0; i < n; i += 8) {
            s += 0x9e3779b97f4a7c15ull;
            uint64_t z = s;
            z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ull;
            z = (z ^ (z >> 27)) * 0x94d049bb133111ebull;
            z ^= z >> 31;
            for (int k = 0; k < 8; ++k) {
                b[i + k] = (unsigned char)(z >> (8 * k));
            }
        }
        return b;
    }

    // Runs f over the data for about `seconds`: calls and the time they took
    template<class F>
    std::pair<uint64_t, double> run_for(F&& f, const unsigned char* data, size_t n, double seconds) {
        uint64_t calls = 0;
        uint64_t acc = 0;
        size_t batch = n >= 65536 ? 16 : n >= 1024 ? 1024 : 16384;
        // Read back through a volatile each call: the compiler cannot know it
        // is the same pointer, so it cannot hoist the hash out of the loop
        const unsigned char* volatile source = data;
        auto t0 = bench::Clock::now();
        double wall = 0;
        do {
            for (size_t i = 0; i < batch; ++i) {
                acc += f(source, n);
            }
            calls += batch;
            wall = bench::seconds_since(t0);
        } while (wall < seconds);
        sink = acc;
        return {calls, wall};
    }

    template<class H>
    auto one_shot() {
        return [](const unsigned char* p, size_t n) {
            return fold(H::of(sgcl::span<const sgcl::byte>(reinterpret_cast<const sgcl::byte*>(p), n)));
        };
    }

    // Runs f (one unit of work a call) for about `seconds`, at least once:
    // the calls and the time they took
    template<class F>
    std::pair<uint64_t, double> run_units(F&& f, double seconds) {
        uint64_t calls = 0;
        uint64_t acc = 0;
        auto t0 = bench::Clock::now();
        double wall = 0;
        do {
            acc += f();
            ++calls;
            wall = bench::seconds_since(t0);
        } while (wall < seconds);
        sink = acc;
        return {calls, wall};
    }

    // The cases of ring and rendezvous over `n` nodes "node-<i>"; -1 for an
    // unknown case
    template<class H>
    int consistent_case(const std::string& what, const std::string& kind, size_t n) {
        sgcl::vector<sgcl::string> names, keys;   // strings hold tracked words: a container of the library
        for (size_t i = 0; i < n; ++i) {
            names.push_back(sgcl::string("node-" + std::to_string(i)));
        }
        for (size_t i = 0; i < 4096; ++i) {
            keys.push_back(sgcl::string("key-" + std::to_string(i * 2654435761u)));
        }
        auto build = [&] {
            H h;
            for (const auto& name : names) {
                h.add(name);
            }
            return h;
        };
        auto report = [&](uint64_t calls, double wall, uint64_t per) {
            std::printf("hash %s nodes=%zu ns/op=%.2f wall=%.2fs\n", what.c_str(), n,
                        wall * 1e9 / double(calls) / double(per), wall);
        };
        if (kind == "build") {
            // ns per add, a structure of n nodes made and dropped per call
            run_units([&] { return uint64_t(build().size()); }, 0.25);
            auto [calls, wall] = run_units([&] { return uint64_t(build().size()); }, 2.0);
            report(calls, wall, n);
            return 0;
        }
        H h = build();
        if (kind == "pick") {
            size_t i = 0;
            auto one = [&] {
                uint64_t acc = 0;
                for (int k = 0; k < 256; ++k) {
                    acc += h.pick(keys[i++ & 4095].as_string_view())->size();
                }
                return acc;
            };
            run_units(one, 0.25);
            auto [calls, wall] = run_units(one, 2.0);
            report(calls, wall, 256);
            return 0;
        }
        if (kind == "churn") {
            // a node added to the n and removed again: ns per add and remove
            const sgcl::string extra("node-extra");
            auto one = [&] {
                h.add(extra);
                return uint64_t(h.remove(extra.as_string_view()));
            };
            run_units(one, 0.25);
            auto [calls, wall] = run_units(one, 2.0);
            report(calls, wall, 1);
            return 0;
        }
        return -1;
    }
}

int main(int argc, char** argv) {
    if (argc < 3 || (std::string(argv[2]) != "sgcl" && std::string(argv[2]) != "xxhash")) {
        std::fprintf(stderr, "usage: hash <crc32|crc32c|crc64|crc64_iso|crc32-portable|crc64-portable|adler32|fnv32|fnv32a|fnv64|fnv64a|fnv128|fnv128a|xxh3_64|xxh3_128|xxh3_64-seeded|xxh32|xxh64|maphash|siphash|string-hash|combine|crc32-copy|ring-build|ring-pick|ring-churn|rendezvous-build|rendezvous-pick|rendezvous-churn> <sgcl|xxhash> [length]\n");
        return 2;
    }
    namespace hash = sgcl::hash;
    std::string what = argv[1];
    size_t n = argc > 3 ? size_t(std::atoll(argv[3])) : 1024;
    for (const char* family : {"ring-", "rendezvous-"}) {
        if (what.starts_with(family) && std::string(argv[2]) == "sgcl") {
            const std::string kind = what.substr(std::strlen(family));
            const int done = family[1] == 'i' ? consistent_case<hash::ring>(what, kind, n)
                                              : consistent_case<hash::rendezvous>(what, kind, n);
            if (done < 0) {
                std::fprintf(stderr, "unknown case %s\n", what.c_str());
                return 2;
            }
            return 0;
        }
    }
    auto data = random_bytes(what == "combine" ? 16 : n);
    auto measure = [&](auto f) {
        run_for(f, data.data(), n, 0.25);   // thrown away
        auto [calls, wall] = run_for(f, data.data(), n, 2.0);
        double ns = wall * 1e9 / double(calls);
        double gbs = what == "combine" ? 0 : double(n) * double(calls) / wall / 1e9;
        std::printf("hash %s length=%zu ns/op=%.2f GB/s=%.2f wall=%.2fs\n", what.c_str(), n, ns, gbs, wall);
    };
    if (std::string(argv[2]) == "xxhash") {
#if SGCL_BENCH_XXHASH
        if (what == "xxh32") {
            measure([](const unsigned char* p, size_t n) { return uint64_t(XXH32(p, n, 0)); });
        } else if (what == "xxh64") {
            measure([](const unsigned char* p, size_t n) { return uint64_t(XXH64(p, n, 0)); });
        } else if (what == "xxh3_64") {
            measure([](const unsigned char* p, size_t n) { return uint64_t(XXH3_64bits(p, n)); });
        } else {
            std::fprintf(stderr, "no xxhash variant of %s\n", what.c_str());
            return 2;
        }
        return 0;
#else
        std::fprintf(stderr, "built without libxxhash\n");
        return 2;
#endif
    }
    if (what == "crc32") {
        measure(one_shot<hash::crc32>());
    } else if (what == "crc32c") {
        measure(one_shot<hash::crc32c>());
    } else if (what == "crc64") {
        measure(one_shot<hash::crc64>());
    } else if (what == "crc64_iso") {
        measure(one_shot<hash::crc64_iso>());
    } else if (what == "crc32-portable") {
        measure([](const unsigned char* p, size_t n) {
            return uint64_t(~hash::detail::crc_update_portable<uint32_t, 0xEDB88320u>(~0u, p, n));
        });
    } else if (what == "crc64-portable") {
        measure([](const unsigned char* p, size_t n) {
            return ~hash::detail::crc_update_portable<uint64_t, 0xC96C5795D7870F42ull>(~0ull, p, n);
        });
    } else if (what == "adler32") {
        measure(one_shot<hash::adler32>());
    } else if (what == "fnv32") {
        measure(one_shot<hash::fnv32>());
    } else if (what == "fnv32a") {
        measure(one_shot<hash::fnv32a>());
    } else if (what == "fnv64") {
        measure(one_shot<hash::fnv64>());
    } else if (what == "fnv64a") {
        measure(one_shot<hash::fnv64a>());
    } else if (what == "fnv128") {
        measure(one_shot<hash::fnv128>());
    } else if (what == "fnv128a") {
        measure(one_shot<hash::fnv128a>());
    } else if (what == "xxh3_64") {
        measure(one_shot<hash::xxh3_64>());
    } else if (what == "xxh3_128") {
        measure(one_shot<hash::xxh3_128>());
    } else if (what == "xxh3_64-seeded") {
        measure([](const unsigned char* p, size_t n) {
            return hash::xxh3_64::of(sgcl::span<const sgcl::byte>(reinterpret_cast<const sgcl::byte*>(p), n), 0x9e3779b97f4a7c15ull);
        });
    } else if (what == "xxh32") {
        measure(one_shot<hash::xxh32>());
    } else if (what == "xxh64") {
        measure(one_shot<hash::xxh64>());
    } else if (what == "maphash") {
        measure(one_shot<hash::maphash>());
    } else if (what == "siphash") {
        static const auto key = sip_key();
        measure([](const unsigned char* p, size_t n) {
            return hash::siphash::of(sgcl::span<const sgcl::byte>(reinterpret_cast<const sgcl::byte*>(p), n), key);
        });
    } else if (what == "string-hash") {
        measure([](const unsigned char* p, size_t n) {
            return sgcl::detail::hash_bytes(p, n);
        });
    } else if (what == "murmur3_32") {
        measure(one_shot<hash::murmur3_32>());
    } else if (what == "murmur3_128") {
        measure([](const unsigned char* p, size_t n) {
            auto [h1, h2] = hash::murmur3_128::of(sgcl::span<const sgcl::byte>(reinterpret_cast<const sgcl::byte*>(p), n));
            return h1 ^ h2;
        });
    } else if (what == "crc-modbus" || what == "crc-mpeg2" || what == "crc-autosar" || what == "crc-nvme" || what == "crc-own") {
        hash::crc_model arc_own{.width = 16, .poly = 0x8005, .init = 0, .refin = true, .refout = true, .xorout = 0};
        static hash::crc_model m;
        m = what == "crc-modbus" ? hash::crc_model::crc16_modbus : what == "crc-mpeg2" ? hash::crc_model::crc32_mpeg_2
          : what == "crc-autosar" ? hash::crc_model::crc32_autosar : what == "crc-nvme" ? hash::crc_model::crc64_nvme : arc_own;
        measure([](const unsigned char* p, size_t n) {
            return hash::crc::of(sgcl::span<const sgcl::byte>(reinterpret_cast<const sgcl::byte*>(p), n), m);
        });
    } else if (what == "crc32-copy") {
        measure([](const unsigned char* p, size_t n) {
            sgcl::tracked_ptr<BytesReader> r(sgcl::make_tracked<BytesReader>(BytesReader{p, n}));
            hash::crc32 h;
            auto got = h.copy_from(sgcl::io::reader(r));
            return fold(h.value()) + (got ? *got : 0);
        });
    } else if (what == "jump") {
        measure([](const unsigned char* p, size_t) {
            uint64_t k;
            std::memcpy(&k, p, 8);
            return uint64_t(hash::jump(k, 1000));
        });
    } else if (what == "combine") {
        measure([](const unsigned char* p, size_t n) {
            uint32_t a;
            std::memcpy(&a, p, 4);
            return uint64_t(hash::crc32::combine(a, a ^ 0x5a5a5a5au, n));
        });
    } else {
        std::fprintf(stderr, "unknown case %s\n", what.c_str());
        return 2;
    }
    return 0;
}
