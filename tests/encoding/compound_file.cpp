//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The compound file ([MS-CFB] v20240423): the specification's own example
// (section 3, its hex dump) read entry for entry; files written here read
// back and listed by olefile (the scratch venv's, run as a program:
// tests/encoding/oracle/cfb_oracle.py), and files others wrote (Office's,
// msoffcrypto-tool's, LibreOffice's) listed by both; the edges of the mini
// stream (4096), of the header's DIFAT (109 FAT sectors), of names (31
// UTF-16 units); version 4 built here by the section 2 layout; damaged
// files (a chain that loops, a sector in two chains, a directory cycle, a
// stream longer than its chain, a DIFAT that loops) refused; the limits;
// the memory a sector and an entry cost; write over a stream that fails
// after part of the file, what it left refused by the reader and olefile.
#include <sgcl/crypto/sha256.h>
#include <sgcl/encoding/compound_file.h>
#include <sgcl/encoding/hex.h>
#include <sgcl/io.h>
#include <tests/common/memory_meter.h>
#include <tests/common/plain_per_object.h>
#include <tests/common/temp_dir.h>
#include <tests/source_root.h>
#include <tests/types.h>
#if !defined(_WIN32)
#include <tests/encoding/reference_runs.h>
#endif

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

using namespace sgcl::encoding;

namespace {
    namespace fs = std::filesystem;
    using Bytes = std::vector<uint8_t>;

    std::string python() {
        const char* home = std::getenv("HOME");
        std::string p = home ? std::string(home) + "/Programming/oracles/venv-g14/bin/python3" : std::string();
        return !p.empty() && fs::exists(p) ? p : std::string();
    }

#define SKIP_WITHOUT_OLEFILE()                                                        \
    if (python().empty())                                                             \
    GTEST_SKIP() << "no ~/Programming/oracles/venv-g14 (olefile)"

    std::string olefile_list(const fs::path& file) {
        std::string c = "'" + python() + "' -I '" + std::string(source_root_text()) + "/tests/encoding/oracle/cfb_oracle.py' list '" + file.string() + "' 2>&1";
        std::string out;
        if (FILE* f = ::popen(c.c_str(), "r")) {
            char buf[4096];
            size_t n;
            while ((n = std::fread(buf, 1, sizeof(buf), f)) > 0) {
                out.append(buf, n);
            }
            ::pclose(f);
        }
        return out;
    }

    sgcl::vector<std::byte> view(const Bytes& b) {
        return sgcl::vector<std::byte>(sgcl::from_range, sgcl::span<const std::byte>(reinterpret_cast<const std::byte*>(b.data()), b.size()));
    }

    Bytes bytes_of(const sgcl::vector<std::byte>& v) {
        return Bytes(reinterpret_cast<const uint8_t*>(v.data()), reinterpret_cast<const uint8_t*>(v.data()) + v.size());
    }

    sgcl::vector<std::byte> data_of(const std::string& s) {
        sgcl::vector<std::byte> v(s.size());
        if (!s.empty()) {
            std::memcpy(v.data(), s.data(), s.size());
        }
        return v;
    }

    // n bytes of a pattern a stream can be told by
    std::string pattern(size_t n, int seed) {
        std::string s(n, '\0');
        uint32_t x = 0x9E3779B9u * uint32_t(seed + 1);
        for (size_t i = 0; i < n; ++i) {
            x = x * 1664525u + 1013904223u;
            s[i] = char(x >> 24);
        }
        return s;
    }

    void put16(Bytes& b, size_t at, uint32_t v) {
        b[at] = uint8_t(v);
        b[at + 1] = uint8_t(v >> 8);
    }

    void put32(Bytes& b, size_t at, uint32_t v) {
        for (int i = 0; i < 4; ++i) {
            b[at + i] = uint8_t(v >> (8 * i));
        }
    }

    void put64(Bytes& b, size_t at, uint64_t v) {
        put32(b, at, uint32_t(v));
        put32(b, at + 4, uint32_t(v >> 32));
    }

    uint32_t get32(const Bytes& b, size_t at) {
        return uint32_t(b[at]) | uint32_t(b[at + 1]) << 8 | uint32_t(b[at + 2]) << 16 | uint32_t(b[at + 3]) << 24;
    }

    // The path as cfb_oracle.py shows it: printable ASCII as it is, the rest \xNN, \uNNNN or \UNNNNNNNN
    std::string shown(std::string_view utf8) {
        std::string out;
        for (size_t i = 0; i < utf8.size();) {
            unsigned char b = utf8[i];
            uint32_t c;
            size_t n = b < 0x80 ? 1 : b >= 0xF0 ? 4 : b >= 0xE0 ? 3 : 2;
            c = n == 1 ? b : b & (0x7F >> n);
            for (size_t k = 1; k < n; ++k) {
                c = (c << 6) | (utf8[i + k] & 0x3F);
            }
            i += n;
            char buf[16];
            if (c >= 0x20 && c < 0x7F && c != '\\') {
                out += char(c);
            } else if (c < 0x100) {
                std::snprintf(buf, sizeof buf, "\\x%02x", c);
                out += buf;
            } else if (c < 0x10000) {
                std::snprintf(buf, sizeof buf, "\\u%04x", c);
                out += buf;
            } else {
                std::snprintf(buf, sizeof buf, "\\U%08x", c);
                out += buf;
            }
        }
        return out;
    }

    // Our listing in cfb_oracle.py's form
    std::string listing(const compound_file& f) {
        std::vector<std::string> rows;
        for (const auto& e : f.entries()) {
            std::string row = shown(e.path.as_string_view()) + "\t";
            if (e.storage) {
                row += "storage 0";
            } else {
                auto data = f.stream(e.path);
                EXPECT_TRUE(data) << e.path.as_string_view();
                sgcl::crypto::sha256 h;
                if (data) {
                    h.update(data->as_slice());
                }
                auto d = h.value();
                row += "stream " + std::to_string(e.size) + " " + std::string(hex::encode(sgcl::span<const std::byte>(d.data(), d.size())).as_string_view());
            }
            rows.push_back(row);
        }
        std::sort(rows.begin(), rows.end());
        std::string out;
        for (auto& r : rows) {
            out += r + "\n";
        }
        return out;
    }

    void save(const fs::path& p, const Bytes& b) {
        std::ofstream(p, std::ios::binary).write(reinterpret_cast<const char*>(b.data()), std::streamsize(b.size()));
    }

    Bytes load_file(const fs::path& p) {
        std::ifstream in(p, std::ios::binary);
        return Bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    }

    Bytes written(compound_file_writer& w) {
        auto b = w.to_bytes();
        EXPECT_TRUE(b);
        return b ? bytes_of(*b) : Bytes();
    }

    // MS-CFB section 3: the example file, byte for byte as its tables and
    // dump give it (the header 3.1, the FAT 3.2, the directory 3.3, the
    // mini FAT 3.4, the mini stream 3.5): a version 3 file of the header and
    // five sectors
    Bytes spec_example() {
        Bytes b(6 * 512, 0);
        static const uint8_t Magic[8] = {0xD0, 0xCF, 0x11, 0xE0, 0xA1, 0xB1, 0x1A, 0xE1};
        std::memcpy(b.data(), Magic, 8);
        put16(b, 0x18, 0x003E);
        put16(b, 0x1A, 0x0003);
        put16(b, 0x1C, 0xFFFE);
        put16(b, 0x1E, 0x0009);
        put16(b, 0x20, 0x0006);
        put32(b, 0x2C, 1);            // one FAT sector
        put32(b, 0x30, 1);            // the directory at sector #1
        put32(b, 0x38, 0x1000);
        put32(b, 0x3C, 2);            // the mini FAT at sector #2
        put32(b, 0x40, 1);
        put32(b, 0x44, 0xFFFFFFFE);
        put32(b, 0x48, 0);
        put32(b, 0x4C, 0);            // DIFAT[0]: sector #0
        for (int i = 1; i < 109; ++i) {
            put32(b, 0x4C + 4 * i, 0xFFFFFFFF);
        }
        // 3.2: FATSECT, ENDOFCHAIN (directory), ENDOFCHAIN (mini FAT), 4, ENDOFCHAIN
        uint32_t fat[5] = {0xFFFFFFFD, 0xFFFFFFFE, 0xFFFFFFFE, 0x00000004, 0xFFFFFFFE};
        for (int i = 0; i < 128; ++i) {
            put32(b, 0x200 + 4 * i, i < 5 ? fat[i] : 0xFFFFFFFF);
        }
        auto name = [&](size_t at, const char* s) {
            for (size_t i = 0; s[i]; ++i) {
                put16(b, at + 2 * i, uint8_t(s[i]));
            }
        };
        // 3.3.1: the root
        name(0x400, "Root Entry");
        put16(b, 0x440, 0x16);
        b[0x442] = 0x05;
        b[0x443] = 0x01;
        put32(b, 0x444, 0xFFFFFFFF);
        put32(b, 0x448, 0xFFFFFFFF);
        put32(b, 0x44C, 1);
        static const uint8_t RootClsid[16] = {0x00, 0x67, 0x61, 0x56, 0x54, 0xC1, 0xCE, 0x11, 0x85, 0x53, 0x00, 0xAA, 0x00, 0xA1, 0xF9, 0x5B};
        std::memcpy(b.data() + 0x450, RootClsid, 16);
        put64(b, 0x46C, 0x01BAB44B13921E80ull);
        put32(b, 0x474, 3);
        put64(b, 0x478, 0x240);
        // 3.3.2: Storage 1
        name(0x480, "Storage 1");
        put16(b, 0x4C0, 0x14);
        b[0x4C2] = 0x01;
        b[0x4C3] = 0x01;
        put32(b, 0x4C4, 0xFFFFFFFF);
        put32(b, 0x4C8, 0xFFFFFFFF);
        put32(b, 0x4CC, 2);
        static const uint8_t StorageClsid[16] = {0x00, 0x61, 0x61, 0x56, 0x54, 0xC1, 0xCE, 0x11, 0x85, 0x53, 0x00, 0xAA, 0x00, 0xA1, 0xF9, 0x5B};
        std::memcpy(b.data() + 0x4D0, StorageClsid, 16);
        put64(b, 0x4E4, 0x01BAB44B12F98800ull);
        put64(b, 0x4EC, 0x01BAB44B13921E80ull);
        // 3.3.3: Stream 1, 0x220 bytes from mini sector #0
        name(0x500, "Stream 1");
        put16(b, 0x540, 0x12);
        b[0x542] = 0x02;
        b[0x543] = 0x01;
        put32(b, 0x544, 0xFFFFFFFF);
        put32(b, 0x548, 0xFFFFFFFF);
        put32(b, 0x54C, 0xFFFFFFFF);
        put32(b, 0x574, 0);
        put64(b, 0x578, 0x220);
        // 3.3.4: unused, free
        put32(b, 0x5C4, 0xFFFFFFFF);
        put32(b, 0x5C8, 0xFFFFFFFF);
        put32(b, 0x5CC, 0xFFFFFFFF);
        // 3.4: the mini FAT, 0 -> 1 -> ... -> 8 -> ENDOFCHAIN
        for (int i = 0; i < 128; ++i) {
            put32(b, 0x600 + 4 * i, i < 8 ? uint32_t(i + 1) : i == 8 ? 0xFFFFFFFE : 0xFFFFFFFF);
        }
        // 3.5: "Data for stream 1" from 0x800, 0x220 bytes, zeros after
        std::string text;
        while (text.size() < 0x220) {
            text += "Data for stream 1";
        }
        std::memcpy(b.data() + 0x800, text.data(), 0x220);
        return b;
    }

    // A version 4 file built by MS-CFB section 2 (4096-byte sectors, the
    // header's sector padded with zeros, 2.2): sector 0 the FAT, 1 the
    // directory, 2 the mini FAT, 3 the mini stream (a stream of `small`
    // bytes), 4.. a stream of `large` bytes
    Bytes version4(const std::string& small, const std::string& large) {
        const size_t S = 4096;
        size_t large_sectors = (large.size() + S - 1) / S;
        Bytes b((5 + large_sectors) * S, 0);
        static const uint8_t Magic[8] = {0xD0, 0xCF, 0x11, 0xE0, 0xA1, 0xB1, 0x1A, 0xE1};
        std::memcpy(b.data(), Magic, 8);
        put16(b, 0x18, 0x003E);
        put16(b, 0x1A, 4);
        put16(b, 0x1C, 0xFFFE);
        put16(b, 0x1E, 12);
        put16(b, 0x20, 6);
        put32(b, 0x28, 1);   // version 4 counts its directory sectors
        put32(b, 0x2C, 1);
        put32(b, 0x30, 1);
        put32(b, 0x38, 0x1000);
        put32(b, 0x3C, 2);
        put32(b, 0x40, 1);
        put32(b, 0x44, 0xFFFFFFFE);
        put32(b, 0x4C, 0);
        for (int i = 1; i < 109; ++i) {
            put32(b, 0x4C + 4 * i, 0xFFFFFFFF);
        }
        auto sector = [&](size_t n) {
            return (n + 1) * S;
        };
        for (size_t i = 0; i < 1024; ++i) {
            uint32_t v = 0xFFFFFFFF;
            if (i == 0) {
                v = 0xFFFFFFFD;
            } else if (i == 1 || i == 2 || i == 3) {
                v = 0xFFFFFFFE;
            } else if (i >= 4 && i < 4 + large_sectors) {
                v = i + 1 == 4 + large_sectors ? 0xFFFFFFFE : uint32_t(i + 1);
            }
            put32(b, sector(0) + 4 * i, v);
        }
        auto entry = [&](size_t i, const char* name, uint8_t type, uint32_t left, uint32_t right, uint32_t child, uint32_t start, uint64_t size) {
            size_t at = sector(1) + 128 * i;
            size_t n = std::strlen(name);
            for (size_t k = 0; k < n; ++k) {
                put16(b, at + 2 * k, uint8_t(name[k]));
            }
            put16(b, at + 0x40, uint32_t((n + 1) * 2));
            b[at + 0x42] = type;
            b[at + 0x43] = 1;
            put32(b, at + 0x44, left);
            put32(b, at + 0x48, right);
            put32(b, at + 0x4C, child);
            put32(b, at + 0x74, start);
            put64(b, at + 0x78, size);
        };
        uint64_t minis = (small.size() + 63) / 64;
        entry(0, "Root Entry", 5, 0xFFFFFFFF, 0xFFFFFFFF, 1, 3, minis * 64);
        entry(1, "Large", 2, 2, 0xFFFFFFFF, 0xFFFFFFFF, 4, large.size());
        entry(2, "Mini", 2, 0xFFFFFFFF, 0xFFFFFFFF, 0xFFFFFFFF, 0, small.size());
        for (size_t i = 3; i < 32; ++i) {
            put32(b, sector(1) + 128 * i + 0x44, 0xFFFFFFFF);
            put32(b, sector(1) + 128 * i + 0x48, 0xFFFFFFFF);
            put32(b, sector(1) + 128 * i + 0x4C, 0xFFFFFFFF);
        }
        for (size_t i = 0; i < 1024; ++i) {
            put32(b, sector(2) + 4 * i, i < minis ? (i + 1 == minis ? 0xFFFFFFFE : uint32_t(i + 1)) : 0xFFFFFFFF);
        }
        std::memcpy(b.data() + sector(3), small.data(), small.size());
        std::memcpy(b.data() + sector(4), large.data(), large.size());
        return b;
    }

    // Two streams of 5000 bytes: our writer's layout, FAT at sector 0, the
    // directory at 1 (the root, "A", "B"), A at sectors 2-11, B at 12-21
    Bytes two_streams() {
        compound_file_writer w;
        EXPECT_TRUE(w.add_stream("A", data_of(pattern(5000, 1))));
        EXPECT_TRUE(w.add_stream("B", data_of(pattern(5000, 2))));
        return written(w);
    }

    constexpr size_t DirAt = 2 * 512;   // sector 1

    errc code_of(const Bytes& b) {
        auto f = compound_file::read(view(b));
        return f ? errc{} : f.error().code();
    }
}

namespace {
    // The review's probe files (c1-office-enc review 2026-10-19, C1), version 4
    // (4096-byte sectors): the header, sector 0 the FAT, sector 1 the
    // directory (the root, child 1; entry 1 a stream "name"), sector 2 data or
    // the mini stream, sector 3 (mini) the mini FAT. near_top: a stream of
    // size 2^64 - 1 over one sector; mini: the root's mini stream of size
    // 2^64 - 128 over one sector, the stream of 100 bytes at mini sector 1000
    Bytes v4_probe(bool mini, const char* name = "A") {
        const size_t S = 4096;
        Bytes b((mini ? 5 : 4) * S, 0);
        static const uint8_t Magic[8] = {0xD0, 0xCF, 0x11, 0xE0, 0xA1, 0xB1, 0x1A, 0xE1};
        std::memcpy(b.data(), Magic, 8);
        put16(b, 0x18, 0x003E);
        put16(b, 0x1A, 4);
        put16(b, 0x1C, 0xFFFE);
        put16(b, 0x1E, 12);
        put16(b, 0x20, 6);
        put32(b, 0x2C, 1);
        put32(b, 0x30, 1);
        put32(b, 0x38, 0x1000);
        put32(b, 0x3C, mini ? 3 : 0xFFFFFFFE);
        put32(b, 0x40, mini ? 1 : 0);
        put32(b, 0x44, 0xFFFFFFFE);
        put32(b, 0x4C, 0);
        for (int i = 1; i < 109; ++i) {
            put32(b, 0x4C + 4 * i, 0xFFFFFFFF);
        }
        size_t fat = S;
        for (size_t i = 0; i < 1024; ++i) {
            put32(b, fat + 4 * i, i == 0 ? 0xFFFFFFFD : (i <= (mini ? 3u : 2u)) ? 0xFFFFFFFE : 0xFFFFFFFF);
        }
        size_t dir = 2 * S;
        auto entry = [&](size_t i, const char* n, uint8_t type, uint32_t child, uint32_t start, uint64_t size) {
            size_t at = dir + 128 * i;
            size_t len = std::strlen(n);
            for (size_t k = 0; k < len; ++k) {
                put16(b, at + 2 * k, uint8_t(n[k]));
            }
            put16(b, at + 0x40, uint32_t((len + 1) * 2));
            b[at + 0x42] = type;
            b[at + 0x43] = 1;
            put32(b, at + 0x44, 0xFFFFFFFF);
            put32(b, at + 0x48, 0xFFFFFFFF);
            put32(b, at + 0x4C, child);
            put32(b, at + 0x74, start);
            put64(b, at + 0x78, size);
        };
        for (size_t i = 0; i < 32; ++i) {
            put32(b, dir + 128 * i + 0x44, 0xFFFFFFFF);
            put32(b, dir + 128 * i + 0x48, 0xFFFFFFFF);
            put32(b, dir + 128 * i + 0x4C, 0xFFFFFFFF);
        }
        if (mini) {
            entry(0, "Root Entry", 5, 1, 2, ~uint64_t(0) - 127);
            entry(1, name, 2, 0xFFFFFFFF, 1000, 100);
            size_t mfat = 4 * S;
            for (size_t i = 0; i < 1024; ++i) {
                put32(b, mfat + 4 * i, i == 1000 ? 1001 : i == 1001 ? 0xFFFFFFFE : 0xFFFFFFFF);
            }
        } else {
            entry(0, "Root Entry", 5, 1, 0xFFFFFFFE, 0);
            entry(1, name, 2, 0xFFFFFFFF, 2, ~uint64_t(0));
        }
        return b;
    }
}

// C1 of the review (2026-10-19): a version 4 size is 64 bits, and one near
// 2^64 rounded up to sectors wrapped to a chain of none: (a) a stream of
// 2^64 - 1 bytes over one sector was accepted and its reader indexed the FAT
// at ENDOFCHAIN (SIGSEGV); (b) a root's mini stream of 2^64 - 128 bytes let
// a stream's mini sector 1000 index past the mini stream's one sector. Both
// refused now (unexpected_end), every size checked against the file before
// any rounding
TEST(CompoundFile, Version4SizesNearTheTop) {
    for (bool mini : {false, true}) {
        auto file = v4_probe(mini);
        auto f = compound_file::read(view(file));
        ASSERT_FALSE(f) << mini;
        EXPECT_EQ(f.error().code(), errc::unexpected_end) << mini;
    }
    // a size just at the file's sectors still reads (the bound is the file's bytes, not a rounding)
    auto file = v4_probe(false);
    put64(file, 2 * 4096 + 128 + 0x78, 4096);
    auto f = compound_file::read(view(file));
    ASSERT_TRUE(f) << f.error().message().as_string_view();
    auto r = f->open_stream("A");
    ASSERT_TRUE(r);
    std::byte buf[8192];
    auto n = r->read(sgcl::span<std::byte>(buf, sizeof buf));
    ASSERT_TRUE(n);
    EXPECT_EQ(*n, 4096u);
}

// A stream's reader at the edges of its span form (DESIGN 833): a read into
// no room takes nothing and the bytes come to the next read, both in a
// sector and at a sector's end; at the stream's end a read gives 0, again
TEST(CompoundFile, AStreamReaderAtItsEdges) {
    auto file = two_streams();
    auto f = compound_file::read(view(file));
    ASSERT_TRUE(f);
    auto r = f->open_stream("A");
    ASSERT_TRUE(r);
    const std::string want = pattern(5000, 1);
    std::string got;
    std::byte buf[512];
    EXPECT_EQ(value_of(r->read(sgcl::span<std::byte>())), 0u);
    for (size_t k : {size_t(100), size_t(412)}) {   // to the first sector's end
        auto n = r->read(sgcl::span<std::byte>(buf, k));
        ASSERT_TRUE(n);
        got.append(reinterpret_cast<const char*>(buf), *n);
        EXPECT_EQ(value_of(r->read(sgcl::span<std::byte>())), 0u);
    }
    EXPECT_EQ(got.size(), 512u);
    for (;;) {
        auto n = r->read(sgcl::span<std::byte>(buf, sizeof buf));
        ASSERT_TRUE(n);
        if (*n == 0) {
            break;
        }
        got.append(reinterpret_cast<const char*>(buf), *n);
    }
    EXPECT_EQ(got, want);
    EXPECT_EQ(value_of(r->read(sgcl::span<std::byte>(buf, sizeof buf))), 0u);
    EXPECT_EQ(value_of(r->read(sgcl::span<std::byte>())), 0u);
}

// MS-CFB section 3: the example's entries and its stream, read as the
// tables give them (Stream 1 of 0x220 bytes in Storage 1, from the mini
// stream); names compared without case
TEST(CompoundFile, SpecExample) {
    auto file = spec_example();
    auto f = compound_file::read(view(file));
    ASSERT_TRUE(f) << f.error().message().as_string_view();
    ASSERT_EQ(f->entries().size(), 2u);
    EXPECT_EQ(f->entries()[0].path, "Storage 1");
    EXPECT_TRUE(f->entries()[0].storage);
    EXPECT_EQ(f->entries()[1].path, "Storage 1/Stream 1");
    EXPECT_FALSE(f->entries()[1].storage);
    EXPECT_EQ(f->entries()[1].size, 0x220u);
    auto data = f->stream("Storage 1/Stream 1");
    ASSERT_TRUE(data);
    std::string text;
    while (text.size() < 0x220) {
        text += "Data for stream 1";
    }
    EXPECT_EQ(std::string(reinterpret_cast<const char*>(data->data()), data->size()), text);
    auto upper = f->find("STORAGE 1/stream 1");
    ASSERT_TRUE(upper);
    EXPECT_EQ(upper->path, "Storage 1/Stream 1");
    EXPECT_FALSE(f->find("Storage 1/Stream 2"));
    EXPECT_FALSE(f->find("Stream 1"));
    auto missing = f->stream("Storage 1");
    ASSERT_FALSE(missing);
    EXPECT_EQ(missing.error().code(), errc::missing_field);
}

// Streams of every size around the mini stream's cutoff (4095 in mini
// sectors, 4096 in sectors, 2.4) and the sector size, storages nested and
// empty: read back the same from memory, from an open file and by path,
// and as a reader in pieces of 7 bytes
TEST(CompoundFile, RoundTripSizes) {
    sgcl_test::TempDir dir("cfb");
    compound_file_writer w;
    std::vector<std::pair<std::string, std::string>> streams;
    size_t sizes[] = {0, 1, 63, 64, 65, 511, 512, 513, 4095, 4096, 4097, 8192, 100000};
    int seed = 0;
    for (size_t n : sizes) {
        std::string path = (seed % 3 == 0 ? std::string() : seed % 3 == 1 ? std::string("Inner/") : std::string("Inner/Deeper/")) + "s" + std::to_string(n);
        streams.push_back({path, pattern(n, seed++)});
        ASSERT_TRUE(w.add_stream(sgcl::string(path), data_of(streams.back().second)));
    }
    ASSERT_TRUE(w.add_storage("Empty"));
    auto file = written(w);
    save(dir.path() / "a.cfb", file);
    auto from_memory = compound_file::read(view(file));
    ASSERT_TRUE(from_memory) << from_memory.error().message().as_string_view();
    auto opened = sgcl::io::open(sgcl::string((dir.path() / "a.cfb").string()));
    ASSERT_TRUE(opened);
    auto from_file = compound_file::open(*opened);
    ASSERT_TRUE(from_file) << from_file.error().message().as_string_view();
    auto by_path = compound_file::load(sgcl::string((dir.path() / "a.cfb").string()));
    ASSERT_TRUE(by_path);
    for (const auto* f : {&*from_memory, &*from_file, &*by_path}) {
        EXPECT_EQ(f->entries().size(), streams.size() + 3);   // Inner, Inner/Deeper, Empty
        EXPECT_TRUE(f->find("Empty") && f->find("Empty")->storage);
        for (auto& [path, data] : streams) {
            auto s = f->stream(sgcl::string(path));
            ASSERT_TRUE(s) << path;
            EXPECT_EQ(bytes_of(*s), Bytes(data.begin(), data.end())) << path;
            auto r = f->open_stream(sgcl::string(path));
            ASSERT_TRUE(r);
            std::string got;
            std::byte buf[7];
            for (;;) {
                auto n = r->read(sgcl::span<std::byte>(buf, sizeof buf));
                ASSERT_TRUE(n);
                if (*n == 0) {
                    break;
                }
                got.append(reinterpret_cast<const char*>(buf), *n);
            }
            EXPECT_EQ(got, data) << path;
        }
    }
    (void)opened->close();
    // deterministic: the same file twice
    EXPECT_EQ(written(w), file);
}

// olefile lists what we write as we do: names past ASCII (Polish, an astral
// character, the \x06 of MS-OFFCRYPTO's storages), 31 UTF-16 units, sizes
// around the cutoff
TEST(CompoundFile, OlefileReadsOurs) {
    SKIP_WITHOUT_OLEFILE();
    sgcl_test::TempDir dir("cfb-ole");
    compound_file_writer w;
    ASSERT_TRUE(w.add_stream("\x06" "DataSpaces/Version", data_of(pattern(76, 1))));
    ASSERT_TRUE(w.add_stream("Zażółć gęślą jaźń", data_of(pattern(4095, 2))));
    ASSERT_TRUE(w.add_stream("astral \xF0\x9F\x98\x80", data_of(pattern(4096, 3))));
    ASSERT_TRUE(w.add_stream(sgcl::string(std::string(31, 'n')), data_of(pattern(0, 4))));
    ASSERT_TRUE(w.add_stream("a/b/c/d", data_of(pattern(70000, 5))));
    ASSERT_TRUE(w.add_storage("empty"));
    for (int i = 0; i < 40; ++i) {
        ASSERT_TRUE(w.add_stream(sgcl::string("many/m" + std::to_string(i)), data_of(pattern(size_t(i) * 37, i))));
    }
    auto file = written(w);
    save(dir.path() / "ours.cfb", file);
    auto f = compound_file::read(view(file));
    ASSERT_TRUE(f);
    EXPECT_EQ(olefile_list(dir.path() / "ours.cfb"), listing(*f));
}

// Files others wrote, listed by olefile and by us alike: Office's agile
// XLSX (the data spaces' storages), when the samples are on disk
TEST(CompoundFile, ReadsFilesOthersWrote) {
    SKIP_WITHOUT_OLEFILE();
    const char* home = std::getenv("HOME");
    fs::path samples = fs::path(home ? home : "") / "Programming/oracles/office-samples";
    int read = 0;
    for (const char* name : {"example_password.xlsx", "example_password.docx", "ecma376standard_password.docx"}) {
        fs::path p = samples / name;
        if (!fs::exists(p)) {
            continue;
        }
        auto f = compound_file::load(sgcl::string(p.string()));
        ASSERT_TRUE(f) << name << ": " << f.error().message().as_string_view();
        EXPECT_EQ(olefile_list(p), listing(*f)) << name;
        ++read;
    }
    if (read == 0) {
        GTEST_SKIP() << "no ~/Programming/oracles/office-samples";
    }
}

// The header's DIFAT holds 109 FAT sectors (2.5): a file of exactly 109 and
// one of 110 (a DIFAT sector of its own), read back and by olefile. 109 FAT
// sectors cover 109 x 128 sectors: the directory, 109 FAT sectors and a
// stream of 13 842 sectors fill them; one sector more takes a 110th FAT
// sector and a DIFAT sector
TEST(CompoundFile, DifatEdge) {
    sgcl_test::TempDir dir("cfb-difat");
    for (size_t sectors : {size_t(13842), size_t(13843)}) {
        compound_file_writer w;
        std::string data = pattern(sectors * 512, int(sectors));
        ASSERT_TRUE(w.add_stream("big", data_of(data)));
        auto file = written(w);
        uint32_t fat = get32(file, 0x2C), difat = get32(file, 0x48);
        EXPECT_EQ(fat, sectors == 13842 ? 109u : 110u);
        EXPECT_EQ(difat, sectors == 13842 ? 0u : 1u);
        auto f = compound_file::read(view(file));
        ASSERT_TRUE(f) << f.error().message().as_string_view();
        auto s = f->stream("big");
        ASSERT_TRUE(s);
        EXPECT_TRUE(bytes_of(*s) == Bytes(data.begin(), data.end()));
        if (!python().empty()) {
            save(dir.path() / "d.cfb", file);
            EXPECT_EQ(olefile_list(dir.path() / "d.cfb"), listing(*f));
        }
    }
}

// Version 4 (4096-byte sectors, 2.2): a file built by section 2's layout,
// its mini stream and a large stream read; a v4 size is 64 bits whole
TEST(CompoundFile, Version4) {
    std::string small = pattern(100, 7), large = pattern(9000, 8);
    auto file = version4(small, large);
    auto f = compound_file::read(view(file));
    ASSERT_TRUE(f) << f.error().message().as_string_view();
    ASSERT_EQ(f->entries().size(), 2u);
    EXPECT_EQ(f->entries()[0].path, "Mini");    // a shorter name first (2.6.4)
    EXPECT_EQ(f->entries()[1].path, "Large");
    auto a = f->stream("Mini");
    auto b = f->stream("large");
    ASSERT_TRUE(a && b);
    EXPECT_EQ(bytes_of(*a), Bytes(small.begin(), small.end()));
    EXPECT_EQ(bytes_of(*b), Bytes(large.begin(), large.end()));
    // a high size word is a size in version 4: past the chain
    put32(file, 2 * 4096 + 128 + 0x7C, 1);
    EXPECT_EQ(code_of(file), errc::unexpected_end);
}

// Names (2.6.1): 1 to 31 UTF-16 units, none of \ : ! (and '/' separates the
// path's names); a name twice in a storage, in another case too (2.6.4's
// comparison), refused; storages made as needed; nothing made by a path refused
TEST(CompoundFile, Names) {
    compound_file_writer w;
    EXPECT_TRUE(w.add_stream(sgcl::string(std::string(31, 'x')), {}));
    auto too_long = w.add_stream(sgcl::string(std::string(32, 'y')), {});
    ASSERT_FALSE(too_long);
    EXPECT_EQ(too_long.error().code(), errc::invalid_value);
    // 30 units and an astral character's two: 32
    EXPECT_FALSE(w.add_stream(sgcl::string(std::string(30, 'z') + "\xF0\x9F\x98\x80"), {}));
    EXPECT_TRUE(w.add_stream(sgcl::string(std::string(29, 'z') + "\xF0\x9F\x98\x80"), {}));
    for (const char* bad : {"a\\b", "a:b", "a!b", "", "a//b", "/a", "a/"}) {
        EXPECT_FALSE(w.add_stream(bad, {})) << bad;
    }
    EXPECT_FALSE(w.add_stream(sgcl::string(std::string("\xC3\x28", 2)), {}));   // not UTF-8
    EXPECT_TRUE(w.add_stream("Dir/Stream", {}));
    EXPECT_FALSE(w.add_stream("DIR/stream", {}));     // the same name
    EXPECT_FALSE(w.add_storage("dir"));               // there already
    EXPECT_FALSE(w.add_stream("Dir/Stream/x", {}));   // a stream is no storage
    EXPECT_TRUE(w.add_storage("dir/Sub/Subsub"));
    auto f = compound_file::read(view(written(w)));
    ASSERT_TRUE(f);
    std::vector<std::string> paths;
    for (auto& e : f->entries()) {
        paths.push_back(std::string(e.path.as_string_view()));
    }
    // the format's order: a level's shorter name first, then uppercase units
    std::vector<std::string> expected = {"Dir", "Dir/Sub", "Dir/Sub/Subsub", "Dir/Stream", std::string(31, 'x'), std::string(29, 'z') + "\xF0\x9F\x98\x80"};
    EXPECT_EQ(paths, expected);
}

// Damaged files (2.1, 4.1): refused, never looped over or read past
TEST(CompoundFile, Corrupt) {
    auto good = two_streams();
    ASSERT_EQ(code_of(good), errc{});
    {
        auto b = good;
        b[0] ^= 1;
        EXPECT_EQ(code_of(b), errc::syntax);
    }
    {
        Bytes b(good.begin(), good.begin() + 511);
        EXPECT_EQ(code_of(b), errc::unexpected_end);
    }
    {
        auto b = good;
        put32(b, 512 + 4 * 11, 2);   // A's last sector back to its first: a loop
        EXPECT_EQ(code_of(b), errc::syntax);
    }
    {
        auto b = good;
        put32(b, DirAt + 2 * 128 + 0x74, 2);   // B starts in A's sectors
        EXPECT_EQ(code_of(b), errc::syntax);
    }
    {
        auto b = good;
        // the tree: B the root's child, A its left; A's left back to B
        ASSERT_EQ(get32(b, DirAt + 0x4C), 2u);
        ASSERT_EQ(get32(b, DirAt + 2 * 128 + 0x44), 1u);
        put32(b, DirAt + 128 + 0x44, 2);
        EXPECT_EQ(code_of(b), errc::syntax);
        put32(b, DirAt + 128 + 0x44, 1);   // A its own sibling
        EXPECT_EQ(code_of(b), errc::syntax);
        put32(b, DirAt + 128 + 0x44, 3);   // a free entry
        EXPECT_EQ(code_of(b), errc::syntax);
        put32(b, DirAt + 128 + 0x44, 1000);   // past the directory
        EXPECT_EQ(code_of(b), errc::syntax);
    }
    {
        auto b = good;
        put64(b, DirAt + 128 + 0x78, 6000);   // 12 sectors over a chain of 10
        EXPECT_EQ(code_of(b), errc::unexpected_end);
    }
    {
        auto b = good;
        put32(b, DirAt + 128 + 0x74, 0x00FFFFFF);   // past the file
        EXPECT_EQ(code_of(b), errc::unexpected_end);
        put32(b, DirAt + 128 + 0x74, 0xFFFFFFFD);   // FATSECT inside a chain
        EXPECT_EQ(code_of(b), errc::syntax);
    }
    {
        auto b = good;
        put32(b, DirAt + 128 + 0x7C, 0xFFFFFFFF);   // version 3: the high word ignored (2.6.3)
        auto f = compound_file::read(view(b));
        ASSERT_TRUE(f);
        EXPECT_EQ(f->find("A")->size, 5000u);
    }
    {
        auto b = good;
        put16(b, DirAt + 128, 0xD800);   // a lone surrogate
        EXPECT_EQ(code_of(b), errc::syntax);
        b = good;
        put16(b, DirAt + 128 + 0x40, 3);   // an odd name length
        EXPECT_EQ(code_of(b), errc::syntax);
        b = good;
        put16(b, DirAt + 128 + 2, '/');   // "A/" : a '/' in a name
        put16(b, DirAt + 128 + 0x40, 6);
        EXPECT_EQ(code_of(b), errc::syntax);
        b = good;
        put16(b, DirAt + 2 * 128, 'A');   // two "A"
        EXPECT_EQ(code_of(b), errc::syntax);
    }
    {
        auto b = good;
        put32(b, 0x2C, 1000);   // more FAT sectors than the file
        EXPECT_EQ(code_of(b), errc::syntax);
        b = good;
        put32(b, 0x4C, 5);   // the FAT in A's sectors: refused one way or another, never read as a table of A's
        EXPECT_NE(code_of(b), errc{});
    }
    // a DIFAT that loops: the 110-FAT file's DIFAT sector names itself next,
    // its count and the FAT's raised so that a second is read
    {
        compound_file_writer w;
        ASSERT_TRUE(w.add_stream("big", data_of(pattern(13843 * 512, 1))));
        auto b = written(w);
        uint32_t d = get32(b, 0x44);
        put32(b, (size_t(d) + 1) * 512 + 508, d);
        put32(b, 0x48, 2);
        put32(b, 0x2C, 109 + 127 + 1);
        EXPECT_EQ(code_of(b), errc::syntax);
    }
}

// The limits: entries past max_entries, a stream past max_stream (its
// reader unbounded), storages nested past what the directory's bytes allow
TEST(CompoundFile, Limits) {
    compound_file_writer w;
    for (int i = 0; i < 10; ++i) {
        ASSERT_TRUE(w.add_stream(sgcl::string("s" + std::to_string(i)), data_of(pattern(100000 + size_t(i), i))));
    }
    auto file = written(w);
    auto nine = compound_file::read(view(file), {.max_entries = 9});
    ASSERT_FALSE(nine);
    EXPECT_EQ(nine.error().code(), errc::limit_exceeded);
    EXPECT_TRUE(compound_file::read(view(file), {.max_entries = 10}));
    auto f = compound_file::read(view(file), {.max_stream = 100000});
    ASSERT_TRUE(f);
    EXPECT_TRUE(f->stream("s0"));
    auto past = f->stream("s1");
    ASSERT_FALSE(past);
    EXPECT_EQ(past.error().code(), errc::limit_exceeded);
    EXPECT_TRUE(f->open_stream("s1"));
    // nesting: the paths' bytes together within four times the
    // directory's (a level of a 1-character name adds 2 bytes to each path
    // below it): 300 levels pass, 3000 do not
    for (size_t depth : {size_t(300), size_t(3000)}) {
        compound_file_writer deep;
        std::string path = "a";
        for (size_t i = 1; i < depth; ++i) {
            path += "/a";
        }
        ASSERT_TRUE(deep.add_storage(sgcl::string(path)));
        auto d = compound_file::read(view(written(deep)));
        if (depth == 300) {
            ASSERT_TRUE(d) << d.error().message().as_string_view();
            EXPECT_EQ(d->entries().size(), 300u);
        } else {
            ASSERT_FALSE(d);
            EXPECT_EQ(d.error().code(), errc::limit_exceeded);
        }
    }
}

// DESIGN 408: an empty handle, an empty writer, a file of the root alone
TEST(CompoundFile, Boundaries) {
    compound_file none;
    EXPECT_TRUE(none.entries().empty());
    EXPECT_FALSE(none.find("a"));
    EXPECT_EQ(none.stream("a").error().code(), errc::missing_field);
    EXPECT_EQ(none.open_stream("a").error().code(), errc::missing_field);
    compound_file_writer empty;
    auto file = written(empty);
    EXPECT_EQ(file.size(), 3u * 512);   // the header, a FAT sector, a directory sector (2.9)
    auto f = compound_file::read(view(file));
    ASSERT_TRUE(f);
    EXPECT_TRUE(f->entries().empty());
    EXPECT_FALSE(f->find(""));
    EXPECT_FALSE(f->find("\xC3\x28"));   // not UTF-8: no entry
    sgcl::io::buffer out;
    ASSERT_TRUE(empty.write(sgcl::io::writer(out)));
    auto d = out.data();
    EXPECT_EQ(Bytes(reinterpret_cast<const uint8_t*>(d.data()), reinterpret_cast<const uint8_t*>(d.data()) + d.size()), file);
    // a writer moved from is the same writer (a move copies the word,
    // package 1274): what either adds, both write
    compound_file_writer from;
    compound_file_writer to(std::move(from));
    ASSERT_TRUE(from.add_storage("S"));
    ASSERT_TRUE(to.add_stream("S/a", data_of(pattern(10, 1))));
    auto twice = from.add_storage("s");   // one name, without case
    ASSERT_FALSE(twice);
    EXPECT_EQ(twice.error().code(), errc::invalid_value);
    const Bytes a = written(from);
    EXPECT_EQ(written(to), a);
    auto both = compound_file::read(view(a));
    ASSERT_TRUE(both);
    EXPECT_EQ(both->entries().size(), 2u);
    sgcl::io::buffer moved_out;
    ASSERT_TRUE(from.write(sgcl::io::writer(moved_out)));
    EXPECT_EQ(moved_out.data().size(), a.size());
}

namespace {
    // A file of n streams of 10 bytes, in the mini stream
    std::string entries_file(size_t n) {
        compound_file_writer w;
        for (size_t i = 0; i < n; ++i) {
            (void)w.add_stream(sgcl::string("stream " + std::to_string(i)), data_of(pattern(10, int(i))));
        }
        auto b = written(w);
        return std::string(b.begin(), b.end());
    }

    // A file of one stream of n sectors
    std::string sectors_file(size_t n) {
        compound_file_writer w;
        (void)w.add_stream("big", data_of(pattern(n * 512, 1)));
        auto b = written(w);
        return std::string(b.begin(), b.end());
    }

    bool read_all(const std::string& d) {
        const sgcl::string held(d);   // the file read keeps its bytes: a string holds them
        auto f = compound_file::read(slice<const byte>(held));
        return f && !f->entries().empty();
    }
}

// Memory (DESIGN 566 point 4): a sector of the file costs its FAT entry
// (4 bytes) and its bit of ownership while the chains are walked, 4.125 B;
// bound 8. An entry: its 128 bytes of directory read whole while the
// trees are walked, its slot record, the path's text (here 9-13 bytes) in
// a std::string and in the entry's managed string, the entry (path,
// flag, size) and its stream record, the sort's index: bound 512 a
// directory entry unmanaged; managed, the entry in its vector and its
// path's string with their headers and size classes, and since DESIGN 886
// the tables (its stream record, 16 B; its mini FAT entry, 4; its share of
// the FAT and of the mini stream's sector list, 2): 261.5 B measured in
// Debug (2026-10-31; 215.7 B unmanaged peak beside it, under the bound of
// 512 above): bound 320 for the managed part alone
TEST(CompoundFileMemory, PerSectorAndEntry) {
    EXPECT_MEMORY_LINEAR([](size_t n) { return sectors_file(n); }, read_all,
                         memory_linearity::Options{.n = 4000, .peak_per_unit = 8, .allocated_per_unit = 16, .which = memory_linearity::memory::unmanaged});
    EXPECT_MEMORY_LINEAR([](size_t n) { return entries_file(n); }, read_all,
                         memory_linearity::Options{.n = 2000, .peak_per_unit = 512, .allocated_per_unit = 1024, .which = memory_linearity::memory::unmanaged});
    EXPECT_MEMORY_LINEAR([](size_t n) { return entries_file(n); }, read_all,
                         memory_linearity::Options{.n = 2000, .peak_per_unit = 320, .allocated_per_unit = 512, .which = memory_linearity::memory::managed});
}

namespace {
    // A stream of n bytes written: the caller's copy moved in, the file's bytes made
    bool write_bytes(size_t n) {
        sgcl::vector<std::byte> data(n);
        compound_file_writer w;
        if (!w.add_stream("s", std::move(data))) {
            return false;
        }
        auto b = w.to_bytes();
        return b && b->size() > n;
    }
}

// Writing: the stream taken over, not copied; the file's bytes made whole
// (to_bytes): the stream's byte and the file's, 2 + the FAT's 4 bytes a
// sector; bound 2.2 a byte (managed: the buffers are vectors)
TEST(CompoundFileMemory, WriterPerByte) {
    EXPECT_MEMORY_LINEAR([](size_t n) { return n; }, write_bytes, memory_linearity::Options{.n = 200000, .peak_per_unit = 2.2, .allocated_per_unit = 2.2});
}

// A file read keeps its allocation tables and its streams' list in managed
// memory (DESIGN 886): the plain memory a compound_file keeps, held, over
// a file of 200 streams (its FAT one entry a sector, 4 B each)
TEST(CompoundFileMemory, AFileReadKeepsItsTablesInManagedMemory) {
    sgcl::encoding::compound_file_writer w;
    for (int k = 0; k < 200; ++k) {
        sgcl::vector<sgcl::byte> data(size_t(k % 2 ? 6000 : 300), sgcl::byte(k));
        ASSERT_TRUE(w.add_stream(sgcl::string(std::string_view("s" + std::to_string(k))), std::move(data)));
    }
    auto file = w.to_bytes();
    ASSERT_TRUE(file);
    const sgcl::vector<sgcl::byte> bytes = std::move(*file);
    const double per = plain_bytes_per_object("compound_file, 200 streams", 100, [&](size_t) {
        return sgcl::encoding::compound_file::read(bytes.as_slice()).value();
    });
    EXPECT_LT(per, 256.0);
}

// read keeps the file's bytes (RULES 4 "Bytes in", DESIGN 887): an object
// with an owner (a vector, a slice, a string) through its family, shared
// where the bytes lie; a span, which has no owner, copied once. On
// 7348e34ea read took the concrete slice alone and its comment spoke of a
// buffer of unmanaged memory the caller keeps, which no slice can hold since
// DESIGN 682 (the module review's D4)
namespace {
    template<class X>
    concept ReadsFamily = sgcl::req::declares<std::remove_cvref_t<X>, sgcl::family::bytes>;
}

TEST(CompoundFile_Tests, ReadKeepsItsBytes) {
    static_assert(requires(const sgcl::vector<std::byte>& v, const sgcl::slice<const std::byte>& s, const sgcl::string& t, const std::vector<std::byte>& sv,
                           sgcl::span<const std::byte> sp, const sgcl::array<std::byte, 4>& a) {
        compound_file::read(v);
        compound_file::read(s);
        compound_file::read(t);
        compound_file::read(sv);
        compound_file::read(sp);
        compound_file::read(a);
        compound_file::read(v, compound_file_limits{});
        compound_file::read(sp, compound_file_limits{});
    });
    static_assert(ReadsFamily<sgcl::vector<std::byte>> && ReadsFamily<sgcl::slice<const std::byte>> && ReadsFamily<sgcl::string>
                  && !ReadsFamily<std::vector<std::byte>> && !ReadsFamily<sgcl::span<const std::byte>>);
    compound_file_writer w;
    ASSERT_TRUE(w.add_stream("A", data_of(pattern(5000, 1))));
    const Bytes file = written(w);
    const Bytes want = bytes_of(data_of(pattern(5000, 1)));
    auto stream_a = [&](const compound_file& f) {
        auto a = f.stream("A");
        return a ? bytes_of(*a) : Bytes();
    };
    // a span: copied, so the caller's buffer may change or go
    std::vector<std::byte> plain(reinterpret_cast<const std::byte*>(file.data()), reinterpret_cast<const std::byte*>(file.data()) + file.size());
    auto from_span = compound_file::read(sgcl::span<const std::byte>(plain));
    ASSERT_TRUE(from_span) << from_span.error().message();
    std::fill(plain.begin(), plain.end(), std::byte(0));
    plain = std::vector<std::byte>();
    EXPECT_EQ(stream_a(*from_span), want);
    // a vector of the library: kept with its owner, a temporary included
    auto from_temporary = compound_file::read(view(file));
    ASSERT_TRUE(from_temporary) << from_temporary.error().message();
    sgcl::collector::force_collect(true);
    EXPECT_EQ(stream_a(*from_temporary), want);
    // the empty file, by either form: the error of a header that is not there
    auto empty_span = compound_file::read(sgcl::span<const std::byte>());
    auto empty_vector = compound_file::read(sgcl::vector<std::byte>());
    ASSERT_FALSE(empty_span);
    ASSERT_FALSE(empty_vector);
    EXPECT_EQ(empty_span.error().code(), empty_vector.error().code());
    EXPECT_EQ(empty_span.error().message(), empty_vector.error().message());
}

#if !defined(_WIN32)
namespace {
    // A stream that takes `room` bytes and then fails: the write that
    // passes the room keeps what fits and answers an error saying how far
    // it got; every later write is counted and refused
    struct CutSink {
        using families = sgcl::families<sgcl::io::family::writer>;

        size_t room = 0;
        std::string got;
        bool failed = false;
        int after = 0;

        explicit CutSink(size_t r) : room(r) {}

        sgcl::expected<size_t, sgcl::io::error> write(sgcl::span<const std::byte> d) {
            if (failed) {
                ++after;
                return sgcl::unexpected(sgcl::io::error(std::make_error_code(std::errc::io_error), "write", "cut"));
            }
            const size_t n = std::min(room, d.size());
            got.append(reinterpret_cast<const char*>(d.data()), n);
            room -= n;
            if (n < d.size()) {
                failed = true;
                return sgcl::unexpected(sgcl::io::error(std::make_error_code(std::errc::io_error), "write", "cut", n));
            }
            return n;
        }
    };

    // The bytes of a compound file a reader needs, as [MS-CFB] lays them
    // out (2.2 the header, 2.3 the FAT, 2.4 the mini FAT, 2.6 the
    // directory, the root entry's stream the mini stream): every sector of
    // the tables whole, and of the mini stream and of each stream of 4096
    // bytes or more the bytes up to its size; the rest of a stream's last
    // sector is padding. A file of the module's writer: version 3 or 4,
    // the FAT's sectors all in the header (no DIFAT)
    struct Needed {
        uint64_t begin = 0, end = 0;
        std::string kind;
    };

    std::vector<Needed> needed_of(const std::string& f) {
        auto u8 = [&](size_t at) { return uint64_t(uint8_t(f[at])); };
        auto le16 = [&](size_t at) { return u8(at) | u8(at + 1) << 8; };
        auto le32 = [&](size_t at) { return le16(at) | le16(at + 2) << 16; };
        auto le64 = [&](size_t at) { return le32(at) | le32(at + 4) << 32; };
        std::vector<Needed> out;
        const uint64_t shift = le16(0x1E), ss = uint64_t(1) << shift;
        const bool v3 = le16(0x1A) == 3;
        auto offset = [&](uint64_t sector) { return ss + sector * ss; };   // sector 0 after the header's sector
        out.push_back({0, 512, "the header"});
        EXPECT_EQ(le32(0x48), 0u) << "a DIFAT: not a file of the writer these tests read";
        std::vector<uint32_t> fat;
        for (uint64_t i = 0; i < le32(0x2C) && i < 109; ++i) {
            const uint64_t sec = le32(0x4C + 4 * i);
            out.push_back({offset(sec), offset(sec) + ss, "a FAT sector"});
            for (uint64_t k = 0; k < ss; k += 4) {
                fat.push_back(uint32_t(le32(size_t(offset(sec) + k))));
            }
        }
        auto chain = [&](uint64_t start) {
            std::vector<uint64_t> c;
            for (uint64_t s = start; s != 0xFFFFFFFEu && s < fat.size() && c.size() <= fat.size(); s = fat[s]) {
                c.push_back(s);
            }
            return c;
        };
        auto whole = [&](uint64_t start, const char* kind) {
            for (uint64_t sec : chain(start)) {
                out.push_back({offset(sec), offset(sec) + ss, kind});
            }
        };
        auto up_to = [&](uint64_t start, uint64_t size, const char* kind) {
            uint64_t k = 0;
            for (uint64_t sec : chain(start)) {
                if (k * ss >= size) {
                    break;
                }
                out.push_back({offset(sec), offset(sec) + std::min(ss, size - k * ss), kind});
                ++k;
            }
        };
        whole(le32(0x30), "a sector of the directory");
        if (le32(0x3C) != 0xFFFFFFFEu) {
            whole(le32(0x3C), "a sector of the mini FAT");
        }
        for (uint64_t sec : chain(le32(0x30))) {
            for (uint64_t at = offset(sec); at < offset(sec) + ss; at += 128) {
                const uint64_t type = u8(size_t(at + 0x42));
                uint64_t size = le64(size_t(at + 0x78));
                if (v3) {
                    size &= 0xFFFFFFFFu;
                }
                if (type == 5 && size > 0) {
                    up_to(le32(size_t(at + 0x74)), size, "the mini stream");
                } else if (type == 2 && size >= 4096) {
                    up_to(le32(size_t(at + 0x74)), size, "a stream's sector");
                }
            }
        }
        return out;
    }

    // The end of the last byte a reader needs: a prefix this long or
    // longer holds every byte of the file but padding
    uint64_t needed_end(const std::vector<Needed>& n) {
        uint64_t end = 0;
        for (const Needed& x : n) {
            end = std::max(end, x.end);
        }
        return end;
    }
}

// write over a stream that fails after part of the file (inventory 1273,
// encoding.23). The page: "A failed write stops the writing: what was
// written before it stays in the stream." Cut at every part of the layout
// (in the header, at its end, in the FAT and the directory, in the mini
// stream, inside a stream larger than the writer's 64 KiB buffer, which
// goes to the stream where it lies, at the last byte a reader needs,
// after it, one byte short of the end): write returns errc::io with
// the stream's error, writes nothing after it, and the stream holds a
// prefix of the file. A prefix missing a byte that is not padding is
// refused by the module's reader, and by olefile told to raise on an
// incorrect file (cfb_oracle.py strict); olefile's default reading, which
// raises on fatal defects alone and reads an incomplete sector as it lies,
// never lists such a prefix as the whole file: it refuses it or lists
// other sizes and bytes. A prefix missing only the zeros that pad the last
// sector holds every byte the chains use: the module's reader and strict
// olefile alike read it as the whole file. Before package 1599 the cut
// at the last byte a reader needs (the last byte of the stream "Last")
// was read as a file, that byte read as zero. Two queries a cut. Runs in
// about 1.5 s.
TEST(CompoundFile_Tests, WriteToAStreamThatFailsHalfWay) {
    SKIP_WITHOUT_OLEFILE();
    compound_file_writer w;
    ASSERT_TRUE(w.add_stream("Small", data_of(pattern(1000, 1))));
    ASSERT_TRUE(w.add_storage("Dir"));
    ASSERT_TRUE(w.add_stream("Dir/Mini", data_of(pattern(4095, 2))));
    ASSERT_TRUE(w.add_stream("Large", data_of(pattern(200000, 3))));
    ASSERT_TRUE(w.add_stream("Last", data_of(pattern(9000, 4))));
    auto whole = w.to_bytes();
    ASSERT_TRUE(whole);
    const std::string full(reinterpret_cast<const char*>(whole->data()), whole->size());
    sgcl_test::TempDir dir("cfb-cut");
    enc_ref::put(dir.path() / "whole.cfb", full);
    enc_ref::runs runs("compound file prefixes by olefile");
    const std::string oracle = enc_ref::q(python()) + " -I " + enc_ref::q(enc_ref::source("tests/encoding/oracle/cfb_oracle.py"));
    auto listed = runs(oracle + " list " + enc_ref::q((dir.path() / "whole.cfb").string()), 60);
    ASSERT_EQ(listed.status, 0) << listed.err;
    ASSERT_NE(listed.out.find("Large\tstream 200000"), std::string::npos) << listed.out;
    // the end of the bytes a reader needs ([MS-CFB]'s layout): what
    // follows is the last sector's padding, which carries nothing
    const size_t last_data = size_t(needed_end(needed_of(full))) - 1;
    ASSERT_LT(last_data, full.size() - 1) << "the last sector ends in padding";
    const std::vector<size_t> cuts = {0, 1, 511, 512, 513, 1024, 2048, 4096, full.size() / 4, full.size() / 2, full.size() - 9000, last_data, last_data + 1, full.size() - 1};
    size_t refused_by_default = 0;
    size_t padding_cuts = 0;
    for (size_t at : cuts) {
        SCOPED_TRACE("cut at " + std::to_string(at) + " of " + std::to_string(full.size()));
        sgcl::tracked_ptr<CutSink> sink = sgcl::make_tracked<CutSink>(at);
        auto r = w.write(sgcl::io::writer(sink));
        ASSERT_FALSE(r);
        EXPECT_EQ(r.error().code(), errc::io);
        ASSERT_TRUE(r.error().io_error());
        EXPECT_EQ(r.error().io_error()->path(), "cut");
        EXPECT_EQ(sink->after, 0) << "nothing written after the failure";
        ASSERT_EQ(sink->got, full.substr(0, at)) << "a prefix of the file";
        auto own = compound_file::read(view(Bytes(sink->got.begin(), sink->got.end())));
        const fs::path f = dir.path() / ("cut" + std::to_string(at) + ".cfb");
        enc_ref::put(f, sink->got);
        auto strict = runs(oracle + " strict " + enc_ref::q(f.string()), 60);
        if (at > last_data) {
            // only the last sector's padding is missing: every byte of
            // every sector a chain uses arrived, and both readers read the
            // whole file's entries and bytes, as from the whole file
            ++padding_cuts;
            ASSERT_TRUE(own) << own.error().message();
            EXPECT_EQ(listing(*own), listed.out);
            EXPECT_EQ(strict.status, 0) << strict.err;
            EXPECT_EQ(strict.out, listed.out);
            continue;
        }
        EXPECT_FALSE(own) << "a prefix missing a byte that is not padding, read as a file" << (own ? "; its listing:\n" + listing(*own) + "the whole's:\n" + listed.out : std::string());
        EXPECT_NE(strict.status, 0) << "olefile, strict, reads a prefix as a file:\n" << strict.out;
        auto lenient = runs(oracle + " list " + enc_ref::q(f.string()), 60);
        if (lenient.status != 0) {
            ++refused_by_default;
        } else {
            EXPECT_NE(lenient.out, listed.out) << "olefile lists a prefix as the whole file";
        }
    }
    EXPECT_EQ(padding_cuts, 2u);
    std::printf("[ refs     ] compound file: %zu cuts, %zu in the last sector's padding, olefile's default reading refused %zu of the others\n", cuts.size(), padding_cuts, refused_by_default);
    // the whole file through the same stream: the control
    sgcl::tracked_ptr<CutSink> sink = sgcl::make_tracked<CutSink>(SIZE_MAX);
    ASSERT_TRUE(w.write(sgcl::io::writer(sink)));
    EXPECT_EQ(sink->got, full);
}

// A prefix of a file cut at every kind of place its layout has ([MS-CFB],
// needed_of): inside the header, a FAT sector, a sector of the directory
// and of the mini FAT, the mini stream's last sector before and after the
// last byte it holds, a stream's last sector before and after its last
// byte: at the start of each kind's last sector, one byte before the end
// of what it holds, at that end. compound_file::read takes a prefix only
// when it holds every byte a reader needs (the padding of the last sector
// may be missing), and then reads every entry and stream of the whole
// file; it refuses every other prefix with errc::unexpected_end (before
// package 1599 it read a sector the file ends inside, the missing bytes
// as zeros). Held against olefile's strict reading (cfb_oracle.py strict),
// which agrees on every cut. Three files: the streams of every kind, the
// mini streams alone (the mini stream last in the file), a stream whose
// last sector is full (no padding). Runs in about 3 s.
TEST(CompoundFile_Tests, APrefixAtEveryKindOfPlace) {
    SKIP_WITHOUT_OLEFILE();
    struct File {
        const char* name;
        std::vector<std::pair<std::string, size_t>> streams;
    };
    const File files[] = {
        {"every kind", {{"Small", 1000}, {"Dir/Mini", 4095}, {"Large", 200000}, {"Last", 9000}}},
        {"mini streams alone", {{"a", 100}, {"b", 3000}, {"c/d", 64}}},
        {"a full last sector", {{"tiny", 10}, {"Even", 8192}}},
    };
    sgcl_test::TempDir dir("cfb-kinds");
    enc_ref::runs runs("compound file kinds by olefile");
    const std::string oracle = enc_ref::q(python()) + " -I " + enc_ref::q(enc_ref::source("tests/encoding/oracle/cfb_oracle.py"));
    size_t cuts_made = 0, taken = 0;
    for (const File& file : files) {
        SCOPED_TRACE(file.name);
        compound_file_writer w;
        int seed = 1;
        for (const auto& [path, size] : file.streams) {
            if (path.find('/') != std::string::npos) {
                ASSERT_TRUE(w.add_storage(sgcl::string(path.substr(0, path.find('/')))));
            }
            ASSERT_TRUE(w.add_stream(sgcl::string(path), data_of(pattern(size, seed++))));
        }
        auto whole = w.to_bytes();
        ASSERT_TRUE(whole);
        const std::string full(reinterpret_cast<const char*>(whole->data()), whole->size());
        const auto needed = needed_of(full);
        const uint64_t end = needed_end(needed);
        ASSERT_LE(end, full.size());
        const fs::path wf = dir.path() / (std::to_string(cuts_made) + "-whole.cfb");
        enc_ref::put(wf, full);
        auto listed = runs(oracle + " strict " + enc_ref::q(wf.string()), 60);
        ASSERT_EQ(listed.status, 0) << listed.err;
        auto own_whole = compound_file::read(view(Bytes(full.begin(), full.end())));
        ASSERT_TRUE(own_whole);
        ASSERT_EQ(listing(*own_whole), listed.out);
        // each kind's last sector in the file: its start + 1, its end - 1, its end
        std::vector<std::pair<uint64_t, std::string>> cuts;
        for (const char* kind : {"the header", "a FAT sector", "a sector of the directory", "a sector of the mini FAT", "the mini stream", "a stream's sector"}) {
            const Needed* last = nullptr;
            for (const Needed& n : needed) {
                if (n.kind == kind && (!last || n.begin > last->begin)) {
                    last = &n;
                }
            }
            if (!last) {
                continue;
            }
            for (uint64_t at : {last->begin + 1, last->end - 1, last->end}) {
                if (at < full.size()) {
                    cuts.push_back({at, kind});
                }
            }
        }
        for (const auto& [at, kind] : cuts) {
            SCOPED_TRACE("cut at " + std::to_string(at) + " of " + std::to_string(full.size()) + ", in the last of " + kind + ", the needed bytes ending at " + std::to_string(end));
            ++cuts_made;
            const std::string prefix = full.substr(0, size_t(at));
            const bool holds = at >= end;
            auto own = compound_file::read(view(Bytes(prefix.begin(), prefix.end())));
            const fs::path f = dir.path() / (std::to_string(cuts_made) + ".cfb");
            enc_ref::put(f, prefix);
            auto strict = runs(oracle + " strict " + enc_ref::q(f.string()), 60);
            // the file form answers as the memory form
            {
                auto opened = sgcl::io::open(sgcl::string(f.string()));
                ASSERT_TRUE(opened);
                auto from_file = compound_file::open(*opened);
                EXPECT_EQ(from_file.has_value(), holds) << (from_file ? std::string() : std::string(from_file.error().message().as_string_view()));
                if (from_file && own) {
                    EXPECT_EQ(listing(*from_file), listing(*own));
                }
                if (!from_file && !holds) {
                    EXPECT_EQ(from_file.error().code(), errc::unexpected_end);
                }
                EXPECT_TRUE(opened->close());
            }
            if (holds) {
                ++taken;
                ASSERT_TRUE(own) << own.error().message();
                EXPECT_EQ(listing(*own), listed.out);
                EXPECT_EQ(strict.status, 0) << "olefile, strict, refuses a prefix holding every needed byte: " << strict.err;
                EXPECT_EQ(strict.out, listed.out);
            } else {
                ASSERT_FALSE(own) << "a prefix without a needed byte, read; its listing:\n" << listing(*own);
                EXPECT_EQ(own.error().code(), errc::unexpected_end) << own.error().message();
                EXPECT_NE(strict.status, 0) << "olefile, strict, reads a prefix without a needed byte:\n" << strict.out;
            }
        }
    }
    EXPECT_GT(taken, 0u);
    std::printf("[ refs     ] compound file kinds: %zu cuts, %zu holding every needed byte\n", cuts_made, taken);
}

// A file given to open that shrinks afterwards: the stream it no longer
// holds fails its read (errc::io, the reader's io::error), never read as
// zeros (before package 1599 the bytes past the new end read as zeros);
// the streams it still holds read as before. Runs in a few milliseconds.
TEST(CompoundFile_Tests, AFileThatShrinksAfterOpening) {
    compound_file_writer w;
    ASSERT_TRUE(w.add_stream("Small", data_of(pattern(1000, 1))));
    ASSERT_TRUE(w.add_stream("Large", data_of(pattern(200000, 3))));
    ASSERT_TRUE(w.add_stream("Last", data_of(pattern(9000, 4))));
    auto whole = w.to_bytes();
    ASSERT_TRUE(whole);
    const std::string full(reinterpret_cast<const char*>(whole->data()), whole->size());
    const uint64_t end = needed_end(needed_of(full));
    sgcl_test::TempDir dir("cfb-shrink");
    const fs::path path = dir.path() / "f.cfb";
    enc_ref::put(path, full);
    auto opened = sgcl::io::open(sgcl::string(path.string()));
    ASSERT_TRUE(opened);
    auto f = compound_file::open(*opened);
    ASSERT_TRUE(f);
    auto before = f->stream("Last");
    ASSERT_TRUE(before);
    fs::resize_file(path, end - 1);   // the stream "Last"'s last byte gone
    auto after = f->stream("Last");
    ASSERT_FALSE(after) << "a byte past the file's end made up";
    EXPECT_EQ(after.error().code(), errc::io);
    auto r = f->open_stream("Last");
    ASSERT_TRUE(r);
    std::vector<std::byte> buf(9000);
    size_t got = 0;
    bool failed = false;
    while (got < buf.size()) {
        auto n = r->read(sgcl::span<std::byte>(buf.data() + got, buf.size() - got));
        if (!n) {
            failed = true;
            break;
        }
        if (*n == 0) {
            break;
        }
        got += *n;
    }
    EXPECT_TRUE(failed);
    EXPECT_LT(got, 9000u);
    auto small = f->stream("Small");
    ASSERT_TRUE(small);
    EXPECT_EQ(std::string(reinterpret_cast<const char*>(small->data()), small->size()), pattern(1000, 1));
    EXPECT_TRUE(opened->close());
}
#endif
