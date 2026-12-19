//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The decoders against input made to cost them (DESIGN 540, P20; the audit's
// compress-a 2, 4, 5, 6, 7, 11 and compress-b 2–10): pax headers of many
// keys and global records copied into many entries (tar), sizes a header
// declares before its data has come (zip, LZ4, Snappy, 7z's folders),
// headers that come a byte a read (gzip, brotli), gzip members that reach
// into the one before, zip local headers that say another thing than the
// central record, 7z coders that decode past their size, key derivations
// for folders never read, entries at the end of a large solid folder, a
// zstd window held twice and matches past it, an xz block that goes on past
// the size its header gives. The archives are made by hand, byte by byte,
// where no writer makes them. A test of memory runs in a child process with
// the managed heap and the resident memory held near what the child holds.
#include <tests/compress/common.h>
#include <tests/common/linearity.h>

#include <sys/resource.h>

#include <bit>
#include <chrono>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

using namespace compress_test;
namespace tar = compress::tar;
namespace zip = compress::zip;
namespace sevenzip = compress::sevenzip;
using gzip = compress::gzip;
using lz4 = compress::lz4;
using snappy = compress::snappy;
using brotli = compress::brotli;
using zstd = compress::zstd;
using xz = compress::xz;
using compress::errc;

namespace {
    // Little-endian, n bytes of v
    void le(std::string& o, uint64_t v, int n) {
        for (int i = 0; i < n; ++i) {
            o += char(uint8_t(v >> (8 * i)));
        }
    }

    uint32_t rd32(const std::string& s, size_t at) {
        uint32_t v = 0;
        for (int i = 3; i >= 0; --i) {
            v = v << 8 | uint8_t(s[at + size_t(i)]);
        }
        return v;
    }

    uint32_t crc_of(const std::string& s) {
        return uint32_t(::crc32(0, reinterpret_cast<const Bytef*>(s.data()), uInt(s.size())));
    }

    std::string message(const compress::error& e) {
        return std::string(e.message().as_string_view());
    }

    size_t peak_rss() {
        rusage u {};
        getrusage(RUSAGE_SELF, &u);
#if defined(__APPLE__)
        return size_t(u.ru_maxrss);          // bytes
#else
        return size_t(u.ru_maxrss) * 1024;   // KiB
#endif
    }

    // In a child process (a death test's: the test run again from its start,
    // alone), f with the managed heap allowed `most` bytes past what it holds
    // and the resident memory to grow by less than that over the call: the
    // child exits 0 when f returns true within both. A managed allocation
    // past the headroom ends the child (out of managed memory), as a
    // reservation of a size the input only declared did
    template<class F>
    [[noreturn]] void bounded_child(size_t most, const F& f) {
        collector::set_memory_limit(collector::get_committed_memory() + most);
        const size_t before = peak_rss();
        const bool ok = f();
        const size_t grew = peak_rss() - before;
        std::_Exit(ok && grew < most ? 0 : 1);
    }

#define EXPECT_BOUNDED(most, f)                                                \
    do {                                                                       \
        GTEST_FLAG_SET(death_test_style, "threadsafe");                        \
        EXPECT_EXIT(bounded_child(most, f), ::testing::ExitedWithCode(0), ""); \
    } while (0)

    constexpr size_t Headroom = size_t(64) << 20;

    // ---- tar ------------------------------------------------------------------

    // A ustar header block of a name, a size and a type flag, its checksum set
    std::string tar_block(const std::string& name, uint64_t size, char flag) {
        std::string h(512, '\0');
        h.replace(0, std::min<size_t>(name.size(), 99), name.substr(0, 99));
        auto octal = [&](size_t at, size_t width, uint64_t v) {
            char buf[32];
            std::snprintf(buf, sizeof buf, "%0*llo", int(width - 1), static_cast<unsigned long long>(v));
            h.replace(at, width - 1, buf);
        };
        octal(100, 8, 0644);
        octal(108, 8, 0);
        octal(116, 8, 0);
        octal(124, 12, size);
        octal(136, 12, 0);
        h[156] = flag;
        h.replace(257, 6, std::string("ustar\0", 6));
        h.replace(263, 2, "00");
        std::memset(&h[148], ' ', 8);
        unsigned sum = 0;
        for (unsigned char c : h) {
            sum += c;
        }
        char buf[16];
        std::snprintf(buf, sizeof buf, "%06o", sum);
        h.replace(148, 6, buf);
        h[154] = '\0';
        h[155] = ' ';
        return h;
    }

    std::string padded(std::string s) {
        s.resize((s.size() + 511) / 512 * 512, '\0');
        return s;
    }

    // "%d %s=%s\n", the length counting itself
    std::string pax_record(const std::string& k, const std::string& v) {
        const size_t size = k.size() + v.size() + 3;
        const size_t digits = std::to_string(size).size();
        size_t total = size + digits;
        if (std::to_string(total).size() != digits) {
            ++total;
        }
        return std::to_string(total) + " " + k + "=" + v + "\n";
    }

    std::string tar_special(char flag, const std::string& records) {
        return tar_block("PaxHeaders/x", records.size(), flag) + padded(records);
    }

    std::string tar_file(const std::string& name, const std::string& data) {
        return tar_block(name, data.size(), '0') + padded(data);
    }

    const std::string TarEnd(1024, '\0');

    // The pax records of an entry, "k=v" each, in order
    std::vector<std::string> pax_of(const tar::entry& e) {
        std::vector<std::string> out;
        for (auto& [k, v] : e.pax) {
            out.push_back(std::string(k.as_string_view()) + "=" + std::string(v.as_string_view()));
        }
        return out;
    }

    // ---- zip ------------------------------------------------------------------

    // One entry by hand: the central record's method, CRC-32 and size (a ZIP64
    // field past 32 bits), the local header's own apart from them
    struct ZipByHand {
        std::string stored;            // the entry's bytes in the archive
        uint16_t method = 0;
        uint32_t crc = 0;
        uint64_t size = 0;
        uint16_t local_flags = 0;
        uint16_t local_method = 0;
        uint32_t local_crc = 0;
        uint32_t local_csize = 0;
        uint32_t local_size = 0;
        std::string local_extra;
        uint64_t central_csize = UINT64_MAX;   // the central record's compressed size: the stored bytes' when not given
    };

    std::string zip_by_hand(const ZipByHand& z) {
        const std::string name = "a.txt";
        std::string out;
        le(out, 0x04034b50, 4);
        le(out, 45, 2);
        le(out, z.local_flags, 2);
        le(out, z.local_method, 2);
        le(out, 0, 2);       // 00:00
        le(out, 0x21, 2);    // 1980-01-01
        le(out, z.local_crc, 4);
        le(out, z.local_csize, 4);
        le(out, z.local_size, 4);
        le(out, name.size(), 2);
        le(out, z.local_extra.size(), 2);
        out += name + z.local_extra + z.stored;
        const bool big = z.size >= 0xFFFFFFFF;
        std::string central;
        le(central, 0x02014b50, 4);
        le(central, 45, 2);
        le(central, 45, 2);
        le(central, z.local_flags & 8, 2);
        le(central, z.method, 2);
        le(central, 0, 2);
        le(central, 0x21, 2);
        le(central, z.crc, 4);
        le(central, z.central_csize == UINT64_MAX ? z.stored.size() : z.central_csize, 4);
        le(central, big ? 0xFFFFFFFF : z.size, 4);
        le(central, name.size(), 2);
        le(central, big ? 12 : 0, 2);
        le(central, 0, 2);
        le(central, 0, 2);
        le(central, 0, 2);
        le(central, 0, 4);
        le(central, 0, 4);   // the local header at 0
        central += name;
        if (big) {
            le(central, 1, 2);
            le(central, 8, 2);
            le(central, z.size, 8);
        }
        const size_t at = out.size();
        out += central;
        le(out, 0x06054b50, 4);
        le(out, 0, 4);
        le(out, 1, 2);
        le(out, 1, 2);
        le(out, central.size(), 4);
        le(out, at, 4);
        le(out, 0, 2);
        return out;
    }

    // "hello" stored, every field of both headers agreeing, no descriptor
    ZipByHand stored_hello() {
        const std::string data = "hello";
        const uint32_t crc = crc_of(data);
        return {.stored = data, .method = 0, .crc = crc, .size = 5, .local_flags = 0, .local_method = 0,
                .local_crc = crc, .local_csize = 5, .local_size = 5};
    }

    // The code a read of the archive's only entry fails with, or none
    optional<errc> zip_read_code(const std::string& archive) {
        auto a = zip::archive::from(bytes(archive));
        if (!a) {
            return a.error().code();
        }
        auto r = a->read(a->entries()[0]);
        if (!r) {
            return r.error().code();
        }
        return nullopt;
    }

    // ---- 7z -------------------------------------------------------------------

    // A number of 7zFormat.txt: the leading ones of the first byte count the bytes after it
    void sz_number(std::string& o, uint64_t v) {
        int n = 0;
        while (n < 8 && v >= (uint64_t(1) << (7 * (n + 1)))) {
            ++n;
        }
        if (n == 8) {
            o += char(0xFF);
            le(o, v, 8);
            return;
        }
        o += char(uint8_t(0xFF << (8 - n)) | uint8_t(v >> (8 * n)));
        le(o, v, n);
    }

    struct SzCoder {
        std::string id;
        std::string props;
    };

    struct SzFolder {
        std::vector<SzCoder> coders;
        std::vector<std::pair<uint64_t, uint64_t>> binds;   // (input, the coder whose output feeds it)
        std::vector<uint64_t> sizes;                        // each coder's output
    };

    // The streams info: the packed streams, the folders (one packed stream
    // each), the substreams' sizes of each folder when given
    std::string sz_streams(const std::vector<uint64_t>& packs, const std::vector<SzFolder>& folders,
                           const std::vector<std::vector<uint64_t>>& substreams = {}) {
        std::string o;
        o += '\x06';
        sz_number(o, 0);
        sz_number(o, packs.size());
        o += '\x09';
        for (auto p : packs) {
            sz_number(o, p);
        }
        o += '\x00';
        o += '\x07';
        o += '\x0B';
        sz_number(o, folders.size());
        o += '\x00';
        for (auto& f : folders) {
            sz_number(o, f.coders.size());
            for (auto& c : f.coders) {
                o += char(c.id.size() | (c.props.empty() ? 0 : 0x20));
                o += c.id;
                if (!c.props.empty()) {
                    sz_number(o, c.props.size());
                    o += c.props;
                }
            }
            for (auto& [in, out] : f.binds) {
                sz_number(o, in);
                sz_number(o, out);
            }
        }
        o += '\x0C';
        for (auto& f : folders) {
            for (auto s : f.sizes) {
                sz_number(o, s);
            }
        }
        o += '\x00';
        if (!substreams.empty()) {
            o += '\x08';
            o += '\x0D';
            for (auto& s : substreams) {
                sz_number(o, s.size());
            }
            o += '\x09';
            for (auto& s : substreams) {
                for (size_t i = 0; i + 1 < s.size(); ++i) {
                    sz_number(o, s[i]);
                }
            }
            o += '\x00';
        }
        o += '\x00';
        return o;
    }

    // The header: the streams, then the files with a name each ("f0",
    // "f1", ...: a count of files is held to the bytes after it, which the
    // names give, as 7-Zip's headers always have them)
    std::string sz_header(const std::string& streams, size_t files) {
        std::string h = "\x01\x04" + streams;
        h += '\x05';
        sz_number(h, files);
        std::string names(1, '\0');   // not external
        for (size_t i = 0; i < files; ++i) {
            for (char c : "f" + std::to_string(i)) {
                names += c;
                names += '\0';
            }
            names += std::string(2, '\0');
        }
        h += '\x11';
        sz_number(h, names.size());
        h += names;
        h += '\x00';
        h += '\x00';
        return h;
    }

    // The signature header, the packed streams, the header
    std::string sz_archive(const std::string& packed, const std::string& header) {
        std::string tail;
        le(tail, packed.size(), 8);
        le(tail, header.size(), 8);
        le(tail, crc_of(header), 4);
        std::string out("7z\xBC\xAF\x27\x1C\x00\x04", 8);
        le(out, crc_of(tail), 4);
        return out + tail + packed + header;
    }

    // n bytes that are not one byte again and again
    std::string pattern(size_t n) {
        std::string s(n, '\0');
        for (size_t i = 0; i < n; ++i) {
            s[i] = char((i * 7 + 3) & 0xFF);
        }
        return s;
    }

    // ---- brotli ---------------------------------------------------------------

    // Bits least significant first, as a stream is written
    struct Bits {
        std::string out;
        uint64_t acc = 0;
        unsigned n = 0;

        void put(uint64_t v, unsigned k) {
            acc |= v << n;
            n += k;
            while (n >= 8) {
                out += char(uint8_t(acc));
                acc >>= 8;
                n -= 8;
            }
        }

        void align() {
            put(0, (8 - n % 8) % 8);
        }
    };

    // RFC 7932's VarLenUint8
    void var8(Bits& b, unsigned v) {
        if (v == 0) {
            b.put(0, 1);
            return;
        }
        b.put(1, 1);
        const unsigned n = unsigned(std::bit_width(v)) - 1;
        b.put(n, 3);
        if (n) {
            b.put(v - (1u << n), n);
        }
    }

    // A simple prefix code of one symbol (read with no bits)
    void one_symbol(Bits& b, unsigned alphabet, unsigned symbol) {
        unsigned bits = 0;
        while ((1u << bits) < alphabet) {
            ++bits;
        }
        b.put(1, 2);   // HSKIP 1: simple
        b.put(0, 2);   // NSYM - 1
        b.put(symbol, bits);
    }

    // A brotli stream of one byte, 0, whose meta-block header holds `types`
    // literal block types: a context map of 64 entries a type and a tree of
    // 256 symbols a type (64 of 7 bits, 64 of 8, 128 of 9: some 60 bytes
    // each), about 70 bytes of header a type; no writer makes one so large
    std::string brotli_many_trees(unsigned types) {
        Bits b;
        b.put(0, 1);        // WBITS 16
        b.put(1, 1);        // ISLAST
        b.put(0, 1);        // ISLASTEMPTY 0
        b.put(0, 2);        // MNIBBLES: 4
        b.put(0, 16);       // MLEN - 1
        var8(b, types - 1); // the literal block types: a code of their types and one of counts, the first count 1
        one_symbol(b, types + 2, 0);
        one_symbol(b, 26, 0);
        b.put(0, 2);
        var8(b, 0);         // one command type
        var8(b, 0);         // one distance type
        b.put(0, 2);        // NPOSTFIX
        b.put(0, 4);        // NDIRECT
        for (unsigned i = 0; i < types; ++i) {
            b.put(0, 2);    // the context modes: LSB6
        }
        // the literal context map: a tree a type, by a code of two symbols of 1 bit; every entry 0
        var8(b, types - 1);
        b.put(0, 1);        // no run-length prefix
        b.put(0, 2);        // HSKIP 0: a complex code
        b.put(7, 4);        // the code-length code: 1 bit for symbol 1 (lengths 1) ...
        for (int i = 1; i < 18; ++i) {
            b.put(0, 2);    // ... and nothing for the others
        }
        for (unsigned i = 0; i < 64 * types; ++i) {
            b.put(0, 1);
        }
        b.put(0, 1);        // no inverse move-to-front
        var8(b, 0);         // the distance context map: one tree
        for (unsigned t = 0; t < types; ++t) {
            b.put(0, 2);    // HSKIP 0
            for (int i = 0; i < 9; ++i) {
                b.put(0, 2);    // the code lengths 1, 2, 3, 4, 0, 5, 17, 6, 16: none
            }
            b.put(7, 4);    // length 7: a code of 1 bit
            b.put(3, 3);    // length 8: 2 bits
            b.put(3, 3);    // length 9: 2 bits (the code-length code complete)
            for (int i = 0; i < 64; ++i) {
                b.put(0, 1);    // 7
            }
            for (int i = 0; i < 64; ++i) {
                b.put(1, 2);    // 8: code 10
            }
            for (int i = 0; i < 128; ++i) {
                b.put(3, 2);    // 9: code 11
            }
        }
        one_symbol(b, 704, 8);  // the command tree: insert 1, copy 2 (cell 0)
        one_symbol(b, 64, 0);   // the distance tree
        b.put(0, 7);            // the command (no bits), the literal 0 (code 0000000)
        b.align();
        return b.out;
    }

    // ---- zstd -----------------------------------------------------------------

    // A zstd frame of a 1 KiB window: 1500 bytes in raw blocks, then a block
    // of one match, `offset` back and 4 long, with no literals; and what it
    // decodes to
    std::pair<std::string, std::string> zstd_far_match(size_t offset) {
        const std::string data = pattern(1500);
        std::string f("\x28\xB5\x2F\xFD\x00\x00", 6);   // no content size, not one segment, a window of 1 KiB
        auto block = [&](const std::string& body, unsigned type, bool last) {
            le(f, (uint64_t(body.size()) << 3) | (type << 1) | (last ? 1 : 0), 3);
            f += body;
        };
        block(data.substr(0, 1024), 0, false);
        block(data.substr(1024), 0, false);
        const uint64_t value = offset + 3;
        const unsigned code = unsigned(std::bit_width(value)) - 1;
        // raw literals of none, one sequence, the codes in RLE mode: literal
        // length 0, offset `code`, match length 1 (4 bytes)
        std::string seq("\x00\x01\x54\x00", 4);
        seq += char(code);
        seq += '\x01';
        le(seq, (value - (uint64_t(1) << code)) | (uint64_t(1) << code), int(code + 8) / 8);   // the offset's bits, the end mark
        block(seq, 2, true);
        std::string expect = data;
        for (int i = 0; i < 4; ++i) {
            expect += expect[expect.size() - offset];
        }
        return {f, expect};
    }

    // A frame of a window descriptor and one empty last block
    std::string zstd_window_frame(uint8_t descriptor) {
        std::string f("\x28\xB5\x2F\xFD\x00", 5);
        f += char(descriptor);
        f += std::string("\x01\x00\x00", 3);
        return f;
    }

    // ---- xz -------------------------------------------------------------------

    uint64_t vli(const std::string& s, size_t& at) {
        uint64_t v = 0;
        for (int i = 0; i < 9; ++i) {
            const uint8_t b = uint8_t(s[at++]);
            v |= uint64_t(b & 0x7F) << (7 * i);
            if (!(b & 0x80)) {
                break;
            }
        }
        return v;
    }

    void put_vli(std::string& o, uint64_t v) {
        while (v >= 0x80) {
            o += char(0x80 | (v & 0x7F));
            v >>= 7;
        }
        o += char(v);
    }

    // An xz stream of one block made again with a block header that gives
    // `declared` as the block's uncompressed size, the index saying the same
    std::string xz_declaring(const std::string& in, uint64_t declared) {
        const size_t hsize = (size_t(uint8_t(in[12])) + 1) * 4;
        const uint8_t flags = uint8_t(in[13]);
        size_t at = 14;
        if (flags & 0x40) {
            vli(in, at);
        }
        if (flags & 0x80) {
            vli(in, at);
        }
        const size_t filters_at = at;
        for (int f = 0; f <= (flags & 3); ++f) {
            vli(in, at);
            const uint64_t n = vli(in, at);
            at += size_t(n);
        }
        std::string h(1, '\0');
        h += char((flags & 3) | 0x80);
        put_vli(h, declared);
        h += in.substr(filters_at, at - filters_at);
        while ((h.size() + 4) % 4) {
            h += '\0';
        }
        h[0] = char((h.size() + 4) / 4 - 1);
        le(h, crc_of(h), 4);
        // the index the footer points to: its one record
        const size_t index_size = (size_t(rd32(in, in.size() - 8)) + 1) * 4;
        const size_t index_at = in.size() - 12 - index_size;
        size_t i = index_at + 1;
        EXPECT_EQ(vli(in, i), 1u);   // one block
        const uint64_t unpadded = vli(in, i);
        const std::string body = in.substr(12 + hsize, index_at - 12 - hsize);   // the data, its padding, its check
        std::string index(1, '\0');
        put_vli(index, 1);
        put_vli(index, unpadded - hsize + h.size());
        put_vli(index, declared);
        while (index.size() % 4) {
            index += '\0';
        }
        le(index, crc_of(index), 4);
        std::string tail;
        le(tail, index.size() / 4 - 1, 4);
        tail += in.substr(6, 2);   // the stream's flags
        std::string footer;
        le(footer, crc_of(tail), 4);
        footer += tail + "YZ";
        return in.substr(0, 12) + h + body + index + footer;
    }
}

// compress-a 2: the records of a pax header indexed by key, so that a
// header of k keys costs O(k), not O(k²) (a header of 1 MiB holds 150 000)
TEST(CompressDecoderBounds_Tests, PaxHeaderOfManyKeysReadInLinearTime) {
    EXPECT_LINEAR(
        [](size_t n) {
            std::string records;
            for (size_t i = 0; i < n; ++i) {
                records += pax_record("k" + std::to_string(i), "v");
            }
            return tar_special('x', records) + tar_file("a", "x") + TarEnd;
        },
        [](const std::string& archive) {
            tar::reader r(dribble{archive, SIZE_MAX});
            auto e = r.next();
            return e && *e ? (*e)->pax.size() : size_t(0);
        },
        linearity::Options{.n = 2000, .max_n = size_t(1) << 16});
}

// A key given again keeps the place of its first, with the last value,
// before and past the keys the index scans (16)
TEST(CompressDecoderBounds_Tests, PaxKeyGivenAgainKeepsItsPlace) {
    std::string records;
    for (int i = 0; i < 20; ++i) {
        records += pax_record("k" + std::to_string(i), "a");
    }
    records += pax_record("k3", "b") + pax_record("k18", "c") + pax_record("k0", "");
    std::string archive = tar_special('x', records) + tar_file("f", "") + TarEnd;
    tar::reader r(dribble{archive, SIZE_MAX});
    auto e = r.next();
    ASSERT_TRUE(e && *e);
    auto pax = pax_of(**e);
    ASSERT_EQ(pax.size(), 19u);   // k0's empty value: no record
    EXPECT_EQ(pax[0], "k1=a");
    EXPECT_EQ(pax[2], "k3=b");
    EXPECT_EQ(pax[17], "k18=c");
    EXPECT_EQ(pax[18], "k19=a");
}

// The global records copied into every entry after them: one header of
// 1 MiB before many empty entries is too_large within a few entries, not a
// megabyte of records copied into each (the old reader copied it into all
// thousand)
TEST(CompressDecoderBounds_Tests, GlobalPaxRecordsCopiedIntoManyEntriesAreBounded) {
    std::string records;
    for (int i = 0; records.size() < 1000000; ++i) {
        records += pax_record("g" + std::to_string(i), "v");
    }
    std::string archive = tar_special('g', records);
    for (int i = 0; i < 1000; ++i) {
        archive += tar_file("f" + std::to_string(i), "");
    }
    archive += TarEnd;
    tar::reader r(dribble{archive, SIZE_MAX});
    size_t entries = 0;
    for (;;) {
        auto e = r.next();
        if (!e) {
            EXPECT_EQ(e.error().code(), errc::too_large);
            EXPECT_NE(message(e.error()).find("global pax records"), std::string::npos) << message(e.error());
            break;
        }
        if (!*e) {
            ADD_FAILURE() << "the archive read to its end";
            break;
        }
        ++entries;
    }
    EXPECT_GT(entries, 0u);
    EXPECT_LT(entries, 100u);
}

// A small global record (git archive's comment) goes into every entry of a
// large archive
TEST(CompressDecoderBounds_Tests, SmallGlobalRecordReachesEveryEntry) {
    std::string archive = tar_special('g', pax_record("comment", "0123456789abcdef0123456789abcdef01234567"));
    for (int i = 0; i < 5000; ++i) {
        archive += tar_file("f" + std::to_string(i), "");
    }
    archive += TarEnd;
    tar::reader r(dribble{archive, SIZE_MAX});
    size_t entries = 0;
    for (;;) {
        auto e = r.next();
        ASSERT_TRUE(e) << message(e.error());
        if (!*e) {
            break;
        }
        ASSERT_EQ(pax_of(**e), std::vector<std::string>{"comment=0123456789abcdef0123456789abcdef01234567"});
        ++entries;
    }
    EXPECT_EQ(entries, 5000u);
}

// Global records over global records: a value again in its place, a record
// taken away (empty value) and given again last; an entry's own over them in
// their place, its others after; a list of many taken away made anew
TEST(CompressDecoderBounds_Tests, GlobalRecordsTakenAwayAndGivenAgain) {
    std::string archive = tar_special('g', pax_record("a", "1") + pax_record("b", "2")) + tar_file("e1", "");
    archive += tar_special('g', pax_record("a", "")) + tar_file("e2", "");
    archive += tar_special('g', pax_record("a", "3")) + tar_file("e3", "");
    archive += tar_special('x', pax_record("c", "4") + pax_record("b", "9")) + tar_file("e4", "");
    for (int i = 1; i <= 100; ++i) {
        archive += tar_special('g', pax_record("k" + std::to_string(i), "v") + pax_record("k" + std::to_string(i - 1), ""));
    }
    archive += tar_file("e5", "") + TarEnd;
    const std::vector<std::vector<std::string>> want = {
        {"a=1", "b=2"}, {"b=2"}, {"b=2", "a=3"}, {"b=9", "a=3", "c=4"}, {"b=2", "a=3", "k100=v"}};
    tar::reader r(dribble{archive, SIZE_MAX});
    for (auto& w : want) {
        auto e = r.next();
        ASSERT_TRUE(e && *e);
        EXPECT_EQ(pax_of(**e), w) << std::string((*e)->name.as_string_view());
    }
    auto end = r.next();
    ASSERT_TRUE(end);
    EXPECT_FALSE(*end);
}

// compress-a 4: zip::archive::read sets aside no more than the compressed
// bytes can make: a central size of 1 GiB over a deflate stream of 7 bytes is
// corrupt with no gigabyte taken (the old read made the whole vector first)
TEST(CompressDecoderBounds_Tests, ZipCentralSizeIsNotSetAsideBeforeTheData) {
    const std::string data = "hello";
    const std::string archive = zip_by_hand({.stored = z_deflate(data, 6, -15), .method = 8, .crc = crc_of(data), .size = uint64_t(1) << 30,
                                             .local_flags = 8, .local_method = 8});
    auto work = [&] {
        auto a = zip::archive::from(bytes(archive));
        if (!a) {
            return false;
        }
        auto r = a->read(a->entries()[0]);
        return !r && r.error().code() == errc::corrupt;
    };
    EXPECT_BOUNDED(Headroom, work);
    auto in_task = [&] {
        auto a = zip::archive::from(bytes(archive));
        if (!a) {
            return false;
        }
        auto r = sgcl::async::spawn(a->async_read(a->entries()[0])).wait();
        return !r && r.error().code() == errc::corrupt;
    };
    EXPECT_BOUNDED(Headroom, in_task);
}

// The compressed size the central record gives is believed only as far as
// the archive holds bytes from the entry on: a stored entry of a hundred
// bytes whose record says 1 GiB - 1 of size and of compressed size (under
// max_size) is corrupt with no gigabyte set aside (P0 final review: the
// reservation trusted the record's compressed size before the first read
// checked it against the archive)
TEST(CompressDecoderBounds_Tests, ZipCompressedSizePastTheArchiveIsNotBelieved) {
    const uint64_t claim = (uint64_t(1) << 30) - 1;
    auto z = stored_hello();
    z.size = claim;
    z.central_csize = claim;
    z.local_flags = 8;
    z.local_crc = z.local_csize = z.local_size = 0;
    const std::string archive = zip_by_hand(z);
    auto work = [&] {
        auto a = zip::archive::from(bytes(archive));
        if (!a) {
            return a.error().code() == errc::corrupt;   // refused at the open: nothing set aside either
        }
        auto r = a->read(a->entries()[0]);
        return !r && r.error().code() == errc::corrupt;
    };
    EXPECT_BOUNDED(Headroom, work);
    auto in_task = [&] {
        auto a = zip::archive::from(bytes(archive));
        if (!a) {
            return a.error().code() == errc::corrupt;
        }
        auto r = sgcl::async::spawn(a->async_read(a->entries()[0])).wait();
        return !r && r.error().code() == errc::corrupt;
    };
    EXPECT_BOUNDED(Headroom, in_task);
}

// What does decompress past the first room is read whole: a deflated entry
// of 3 MB of zeros (about 1030 to 1) and a bzip2 one of 4 MB (far past
// 1032 to 1: its room starts at 64 KB and doubles)
TEST(CompressDecoderBounds_Tests, ZipEntriesGrowPastTheirFirstRoom) {
    const std::string zeros(3 << 20, '\0');
    const std::string text4 = std::string(4 << 20, 'z');
    io::buffer sink;
    zip::writer w(sink);
    ASSERT_TRUE(w.add(string("zeros"), bytes(zeros)));
    zip::entry e;
    e.name = "text";
    e.method = zip::method::bzip2;
    auto ew = w.create(e);
    ASSERT_TRUE(ew);
    ASSERT_TRUE(ew->write(bytes(text4)));
    ASSERT_TRUE(w.close());
    std::string archive(reinterpret_cast<const char*>(sink.data().data()), sink.size());
    auto a = zip::archive::from(bytes(archive));
    ASSERT_TRUE(a);
    auto z = a->read(string("zeros"));
    ASSERT_TRUE(z) << message(z.error());
    EXPECT_TRUE(text(*z) == zeros);
    auto t = a->read(string("text"));
    ASSERT_TRUE(t) << message(t.error());
    EXPECT_TRUE(text(*t) == text4);
    auto ta = sgcl::async::spawn(a->async_read(*a->find(string("text")))).wait();
    ASSERT_TRUE(ta);
    EXPECT_TRUE(text(*ta) == text4);
}

// compress-a 11: the local header against the central record. The method
// always; with no descriptor (bit 3 clear) the CRC-32 and both sizes, the
// ZIP64 ones from the local extra field. The old reader read the data by
// the central record whatever the local header said
TEST(CompressDecoderBounds_Tests, ZipLocalHeaderAgreesWithTheCentralRecord) {
    // every field agreeing: read
    EXPECT_EQ(zip_read_code(zip_by_hand(stored_hello())), nullopt);
    // the method: deflate in the local header over stored data, with a descriptor
    auto m = stored_hello();
    m.local_flags = 8;
    m.local_method = 8;
    m.local_crc = m.local_csize = m.local_size = 0;
    EXPECT_EQ(zip_read_code(zip_by_hand(m)), errc::corrupt);
    m.local_method = 0;
    EXPECT_EQ(zip_read_code(zip_by_hand(m)), nullopt);   // with a descriptor the local CRC and sizes are 0
    // the CRC-32, the compressed size, the size: each refused alone
    auto c = stored_hello();
    c.local_crc ^= 1;
    EXPECT_EQ(zip_read_code(zip_by_hand(c)), errc::corrupt);
    auto cs = stored_hello();
    cs.local_csize = 6;
    EXPECT_EQ(zip_read_code(zip_by_hand(cs)), errc::corrupt);
    auto s = stored_hello();
    s.local_size = 4;
    EXPECT_EQ(zip_read_code(zip_by_hand(s)), errc::corrupt);
    // ZIP64 local sizes: all ones, the extra field holding them, the uncompressed first
    auto big = stored_hello();
    big.local_csize = big.local_size = 0xFFFFFFFF;
    std::string extra;
    le(extra, 1, 2);
    le(extra, 16, 2);
    le(extra, 5, 8);
    le(extra, 5, 8);
    big.local_extra = extra;
    EXPECT_EQ(zip_read_code(zip_by_hand(big)), nullopt);
    big.local_extra[4 + 8] = 6;   // the compressed size 6
    EXPECT_EQ(zip_read_code(zip_by_hand(big)), errc::corrupt);
    big.local_extra.clear();      // all ones and no field
    EXPECT_EQ(zip_read_code(zip_by_hand(big)), errc::corrupt);
    big.local_extra = extra.substr(0, 12);   // a field too short for both
    big.local_extra[2] = 8;
    EXPECT_EQ(zip_read_code(zip_by_hand(big)), errc::corrupt);
    // only the size all ones: the field holds it alone
    auto one = stored_hello();
    one.local_size = 0xFFFFFFFF;
    one.local_extra = extra.substr(0, 4 + 8);
    one.local_extra[2] = 8;
    EXPECT_EQ(zip_read_code(zip_by_hand(one)), nullopt);
}

// The same checks when a task reads the archive from a file (the local
// header read on the pool) and when its reader is read
TEST(CompressDecoderBounds_Tests, ZipLocalHeaderCheckedInATaskAndByAReader) {
    scratch_dir scratch("sgcl-p20-zip");
    auto m = stored_hello();
    m.local_flags = 8;
    m.local_method = 8;
    const auto path = scratch.path() / "m.zip";
    {
        std::string data = zip_by_hand(m);
        std::ofstream(path, std::ios::binary).write(data.data(), std::streamsize(data.size()));
    }
    auto a = zip::archive::open(string(path.string()));
    ASSERT_TRUE(a);
    auto r = sgcl::async::spawn(a->async_read(a->entries()[0])).wait();
    ASSERT_FALSE(r);
    EXPECT_EQ(r.error().code(), errc::corrupt);
    EXPECT_NE(message(r.error()).find("method"), std::string::npos) << message(r.error());
    auto rd = a->reader(a->entries()[0]);
    ASSERT_TRUE(rd);
    EXPECT_FALSE(rd->read_all());
    ASSERT_TRUE(a->close());
}

// compress-a 5: an LZ4 frame's content size believed only as far as its
// bytes can make it; a frame of 19 bytes saying 1 GiB is corrupt with no
// gigabyte set aside
TEST(CompressDecoderBounds_Tests, Lz4ContentSizeIsNotSetAsideBeforeTheData) {
    auto frame = [](uint64_t content, const std::string& stored) {
        std::string f("\x04\x22\x4D\x18", 4);
        std::string d;
        d += char(0x68);   // version 01, independent blocks, a content size
        d += char(0x40);   // blocks of 64 KB
        le(d, content, 8);
        f += d;
        f += char((sgcl::hash::detail::xxh32(reinterpret_cast<const unsigned char*>(d.data()), d.size(), 0) >> 8) & 0xFF);
        for (size_t at = 0; at < stored.size(); at += 65536) {
            const std::string part = stored.substr(at, 65536);
            le(f, part.size() | 0x80000000u, 4);
            f += part;
        }
        le(f, 0, 4);
        return f;
    };
    const std::string claims = frame(uint64_t(1) << 30, "");
    auto work = [&] {
        auto r = lz4::decompress(bytes(claims));
        return !r && r.error().code() == errc::corrupt;
    };
    EXPECT_BOUNDED(Headroom, work);
    const std::string huge = frame(uint64_t(1) << 62, "");
    auto unlimited = [&] {
        auto r = lz4::decompress(bytes(huge), compress::limits{.max_size = UINT64_MAX, .max_memory = UINT64_MAX});
        return !r && r.error().code() == errc::corrupt;
    };
    EXPECT_BOUNDED(Headroom, unlimited);
    // a content size the data makes: read whole
    const std::string data = pattern(300000);
    auto r = lz4::decompress(bytes(frame(data.size(), data)));
    ASSERT_TRUE(r) << message(r.error());
    EXPECT_TRUE(text(*r) == data);
}

// A Snappy block's length past 22 times its bytes is corrupt before
// anything is set aside; a block of runs (copies of 64 bytes from 3, the
// most a byte makes) is read
TEST(CompressDecoderBounds_Tests, SnappyLengthPastWhatTheBlockMakesIsCorrupt) {
    const std::string block = std::string("\x80\x80\x80\x80\x02", 5) + "abc";   // 2^29 bytes from 3
    auto work = [&] {
        auto r = snappy::decompress_block(bytes(block));
        return !r && r.error().code() == errc::corrupt;
    };
    EXPECT_BOUNDED(Headroom, work);
    const std::string runs(1 << 20, 'a');
    auto r = snappy::decompress_block(snappy::compress_block(bytes(runs)));
    ASSERT_TRUE(r) << message(r.error());
    EXPECT_TRUE(text(*r) == runs);
    // the limit still first: 4 GB from 5 bytes is too_large
    EXPECT_EQ(snappy::decompress_block(bytes(std::string("\xff\xff\xff\xff\x0f", 5))).error().code(), errc::too_large);
}

namespace {
    // A gzip member of no data whose header holds a name of n bytes
    std::string gzip_named(size_t n) {
        std::string g("\x1f\x8b\x08\x08\x00\x00\x00\x00\x00\x03", 10);
        g += std::string(n, 'a');
        g += '\0';
        g += std::string("\x03\x00", 2);   // an empty fixed block
        g += std::string(8, '\0');          // the CRC-32 and the size of nothing
        return g;
    }
}

// compress-a 6: a gzip header that comes a byte a read is looked at once,
// not once a byte (the old reader searched the name from its start after
// every read)
TEST(CompressDecoderBounds_Tests, GzipHeaderReadAByteAtATimeInLinearTime) {
    EXPECT_LINEAR(
        [](size_t n) {
            return gzip_named(n);
        },
        [](const std::string& g) {
            gzip::reader r(dribble{g, 1});
            auto all = r.read_all();
            return all && all->empty();
        },
        linearity::Options{.n = 4096, .max_n = size_t(1) << 19});
}

// Every field of the header read a byte at a time and whole alike: the
// extra field, the name, the comment, the header's CRC-16; cut short,
// unexpected_end; one header after another (two members)
TEST(CompressDecoderBounds_Tests, GzipHeaderFieldsAByteAtATime) {
    std::string h("\x1f\x8b\x08\x1e\x00\x00\x00\x00\x00\x03", 10);   // FEXTRA, FNAME, FCOMMENT, FHCRC
    le(h, 1000, 2);
    h += std::string(1000, 'x');
    h += std::string("name") + '\0' + "comment" + '\0';
    le(h, crc_of(h) & 0xFFFF, 2);
    const std::string body = text(gzip::compress("data")).substr(10);   // the deflate data and the trailer of "data"
    const std::string member = h + body;
    for (size_t step : {size_t(1), size_t(7), size_t(1) << 20}) {
        gzip::reader r(dribble{member + member, step});
        auto head = r.header();
        ASSERT_TRUE(head) << message(head.error());
        EXPECT_EQ(std::string(head->name.as_string_view()), "name");
        EXPECT_EQ(std::string(head->comment.as_string_view()), "comment");
        EXPECT_EQ(head->extra.size(), 1000u);
        auto all = r.read_all();
        ASSERT_TRUE(all) << step;
        EXPECT_EQ(text(*all), "datadata");
    }
    auto whole = gzip::decompress(bytes(member));
    ASSERT_TRUE(whole);
    EXPECT_EQ(text(*whole), "data");
    gzip::reader cut(dribble{h.substr(0, 1015), 1});   // inside the name
    EXPECT_FALSE(cut.read_all());
    ASSERT_TRUE(cut.last_error());
    EXPECT_EQ(cut.last_error()->code(), errc::unexpected_end);
}

// compress-a 7: each member of a gzip stream is its own DEFLATE stream: a
// second member that begins with a match is refused in memory as by the
// reader and zlib (the old decompress took it from the first member's bytes)
TEST(CompressDecoderBounds_Tests, GzipMemberDoesNotReachIntoTheOneBefore) {
    const std::string first = text(gzip::compress("abc"));
    std::string second("\x1f\x8b\x08\x00\x00\x00\x00\x00\x00\x03", 10);
    second += std::string("\x03\x02\x00", 3);   // a fixed block: length 3, distance 1, the end
    le(second, crc_of("ccc"), 4);
    le(second, 3, 4);
    auto r = gzip::decompress(bytes(first + second));
    ASSERT_FALSE(r);
    EXPECT_EQ(r.error().code(), errc::corrupt);
    gzip::reader rd(dribble{first + second, SIZE_MAX});
    EXPECT_FALSE(rd.read_all());
    std::string z;
    EXPECT_FALSE(z_inflate(first + second, 31, z));
    // members of their own: both, one after the other
    auto two = gzip::decompress(bytes(first + text(gzip::compress("def"))));
    ASSERT_TRUE(two);
    EXPECT_EQ(text(*two), "abcdef");
}

// compress-b 2: the folders' table is never larger than the packed streams
// before it; a header that says 5 000 000 folders over zeros is corrupt
// before any table is made (the old one made 640 MB of empty folders)
TEST(CompressDecoderBounds_Tests, SevenZipFolderCountIsBoundedBeforeTheTable) {
    std::string header("\x01\x04\x07\x0B", 4);
    sz_number(header, 5000000);
    header += '\x00';
    header += std::string(15000010, '\0');
    const std::string archive = sz_archive("", header);
    auto work = [&] {
        auto a = sevenzip::archive::from(bytes(archive));
        return !a && a.error().code() == errc::corrupt;
    };
    EXPECT_BOUNDED(size_t(256) << 20, work);
    // three folders over two packed streams: corrupt; two over two past a limit of one entry: too_large
    const SzFolder copy{{{std::string(1, '\0'), ""}}, {}, {4}};
    const std::string three_folders = sz_archive("abcdefgh", sz_header(sz_streams({4, 4}, {copy, copy, copy}), 3));
    auto three = sevenzip::archive::from(bytes(three_folders));
    ASSERT_FALSE(three);
    EXPECT_EQ(three.error().code(), errc::corrupt);
    const std::string two = sz_archive("abcdefgh", sz_header(sz_streams({4, 4}, {copy, copy}), 2));
    auto ok = sevenzip::archive::from(bytes(two));
    ASSERT_TRUE(ok) << message(ok.error());
    EXPECT_EQ(text(*ok->read(ok->entries()[1])), "efgh");
    auto limited = sevenzip::archive::from(bytes(two), compress::limits{.max_entries = 1});
    ASSERT_FALSE(limited);
    EXPECT_EQ(limited.error().code(), errc::too_large);
}

// compress-b 3: a brotli meta-block header read a part at a time: one that
// comes a byte a read costs about a part again for each byte, not the whole
// header so far (the old decoder parsed it from its start after every read)
TEST(CompressDecoderBounds_Tests, BrotliHeaderReadAByteAtATimeInLinearTime) {
    EXPECT_LINEAR(
        [](size_t n) {
            return brotli_many_trees(unsigned(n));
        },
        [](const std::string& s) {
            brotli::reader r(dribble{s, 1});
            auto all = r.read_all();
            return all && all->size() == 1;
        },
        linearity::Options{.n = 16, .max_n = 256});
}

// The header in parts decodes as the header whole: in memory and in pieces
// of every size, with 2, 17 (past the scan of 16) and 256 types; cut in its
// middle, unexpected_end
TEST(CompressDecoderBounds_Tests, BrotliHeaderInPartsDecodesAsWhole) {
    for (unsigned types : {2u, 17u, 256u}) {
        const std::string s = brotli_many_trees(types);
        auto whole = brotli::decompress(bytes(s));
        ASSERT_TRUE(whole) << types << ": " << message(whole.error());
        EXPECT_EQ(text(*whole), std::string(1, '\0'));
        for (size_t step : {size_t(1), size_t(7), size_t(4096)}) {
            brotli::reader r(dribble{s, step});
            auto all = r.read_all();
            ASSERT_TRUE(all) << types << " " << step;
            EXPECT_EQ(text(*all), std::string(1, '\0'));
        }
        brotli::reader cut(dribble{s.substr(0, s.size() / 2), 1});
        EXPECT_FALSE(cut.read_all());
        ASSERT_TRUE(cut.last_error());
        EXPECT_EQ(cut.last_error()->code(), errc::unexpected_end);
    }
}

// compress-b 4: a coder whose data goes on past its size in the header is
// corrupt, also when the stream ends in the same fill that reached the size
// (LZMA2 in a window smaller than the output), when Deflate decodes it all
// at once, and under a filter over a longer input
TEST(CompressDecoderBounds_Tests, SevenZipCoderPastItsSizeIsCorrupt) {
    const std::string data = pattern(10050);
    std::string lzma2("\x01", 1);   // a stored chunk with a dictionary reset, of 10050 bytes, then the end
    lzma2 += char(10049 >> 8);
    lzma2 += char(10049 & 0xFF);
    lzma2 += data;
    lzma2 += '\0';
    const std::string deflated = z_deflate(data, 6, -15);
    auto read_code = [](const std::string& archive) -> optional<errc> {
        auto a = sevenzip::archive::from(bytes(archive));
        if (!a) {
            return a.error().code();
        }
        auto r = a->read(a->entries()[0]);
        return r ? optional<errc>() : optional<errc>(r.error().code());
    };
    for (uint64_t size : {uint64_t(10000), uint64_t(10050)}) {
        const optional<errc> want = size == 10050 ? optional<errc>() : optional<errc>(errc::corrupt);
        // LZMA2 of a 4 KiB dictionary: the window 4 KiB
        const SzFolder l{{{"\x21", std::string(1, '\0')}}, {}, {size}};
        EXPECT_EQ(read_code(sz_archive(lzma2, sz_header(sz_streams({lzma2.size()}, {l}), 1))), want) << "LZMA2 " << size;
        const SzFolder d{{{"\x04\x01\x08", ""}}, {}, {size}};
        EXPECT_EQ(read_code(sz_archive(deflated, sz_header(sz_streams({deflated.size()}, {d}), 1))), want) << "Deflate " << size;
        // Delta over Copy: the filter's output against its input's
        const SzFolder f{{{"\x03", std::string(1, '\0')}, {std::string(1, '\0'), ""}}, {{0, 1}}, {size, 10050}};
        EXPECT_EQ(read_code(sz_archive(data, sz_header(sz_streams({data.size()}, {f}), 1))), want) << "Delta " << size;
    }
}

// compress-b 5: 7zAES keys are derived when a folder's data is first read:
// walking past twenty encrypted folders with salts of their own and 2^24
// rounds each derives none (the old walk derived every one, 0.4 s each)
TEST(CompressDecoderBounds_Tests, SevenZipWalkDerivesNoKeyForFoldersNotRead) {
    std::string packed;
    std::vector<uint64_t> packs;
    std::vector<SzFolder> folders;
    for (int i = 0; i < 20; ++i) {
        std::string props;
        props += char(0xC0 | 24);   // a salt and an IV, k = 24
        props += char(0xFF);        // 16 bytes each
        props += std::string(15, 's') + char(i);
        props += std::string(16, 'i');
        folders.push_back({{{"\x06\xF1\x07\x01", props}}, {}, {1}});
        packed += std::string(16, char(i));
        packs.push_back(16);
    }
    const std::string archive = sz_archive(packed, sz_header(sz_streams(packs, folders), 20));
    const std::string password = "pw";
    sevenzip::options o;
    o.password = sgcl::crypto::secret_text(password);
    auto a = sevenzip::archive::from(bytes(archive), o);
    ASSERT_TRUE(a) << message(a.error());
    size_t n = 0;
    const double work = linearity::work_of([&] {
        for (auto& [e, r] : a->walk()) {
            EXPECT_TRUE(e.encrypted);
            ++n;
        }
    });
    EXPECT_EQ(n, 20u);
    // the walk's work and not its wall-clock time (a bound of 1 s before,
    // which a loaded machine stretches): one derivation is 0.4 s, twenty
    // are 8; the walk derives none
    EXPECT_LT(work, 0.1 * sanitizer::work_factor) << work * 1e3 << " ms of nominal work (instructions / 8e9)";
}

// The rounds of an archive's derivations are held to a budget: a key made
// before costs none, no hashing (k = 63) costs none, a new salt past the
// budget is refused; the key is the derivation's
TEST(CompressDecoderBounds_Tests, SevenZipKeyDerivationsHeldToABudget) {
    namespace aes7 = sgcl::compress::detail::sevenzip_aes;
    aes7::Keys keys("pw", uint64_t(1) << 12);
    aes7::Props p;
    p.k = 10;
    p.salt_size = 16;
    auto key = sgcl::crypto::detail::SecretAccess::make<32>();
    for (int i = 0; i < 4; ++i) {
        p.salt[0] = uint8_t(i);
        EXPECT_EQ(keys.get(p, key), aes7::Keys::Got::key) << i;
    }
    p.salt[0] = 4;
    EXPECT_EQ(keys.get(p, key), aes7::Keys::Got::over_budget);   // a fifth salt: past 2^12 rounds
    p.salt[0] = 2;
    EXPECT_EQ(keys.get(p, key), aes7::Keys::Got::key);    // made before
    EXPECT_TRUE(key == aes7::derive(aes7::Password("pw"), p));
    p.k = aes7::NoHash;
    p.salt[0] = 9;
    EXPECT_EQ(keys.get(p, key), aes7::Keys::Got::key);
    // cleared (an archive's close): the password and the keys made gone, a
    // key made before refused too, the password still known as given
    EXPECT_TRUE(keys.holds_secret());
    keys.clear();
    EXPECT_FALSE(keys.holds_secret());
    EXPECT_TRUE(keys.has_password());
    p.salt[0] = 2;
    p.k = 10;
    EXPECT_EQ(keys.get(p, key), aes7::Keys::Got::cleared);
    keys.clear();
    EXPECT_FALSE(keys.holds_secret());
    // the archive's budget: four keys of k = 24
    EXPECT_EQ(aes7::MaxTotalRounds, uint64_t(4) << 24);
}

// compress-b 6: reading an entry decodes its folder from the start: the
// entry's end, not its size, is held against max_size (the old read decoded
// up to 2 GiB of a folder for an entry of 10 bytes)
TEST(CompressDecoderBounds_Tests, SevenZipEntryEndHeldAgainstTheLimit) {
    const uint64_t first = uint64_t(1) << 31;
    const SzFolder copy{{{std::string(1, '\0'), ""}}, {}, {first + 10}};
    const std::string archive = sz_archive(std::string(16, 'p'), sz_header(sz_streams({16}, {copy}, {{first, 10}}), 2));
    auto a = sevenzip::archive::from(bytes(archive));
    ASSERT_TRUE(a) << message(a.error());
    ASSERT_EQ(a->entries().size(), 2u);
    const sevenzip::entry e = a->entries()[1];
    EXPECT_EQ(e.offset, first);
    EXPECT_EQ(e.size, 10u);
    auto r = a->read(e);
    ASSERT_FALSE(r);
    EXPECT_EQ(r.error().code(), errc::too_large);
    auto rd = a->reader(e);
    ASSERT_TRUE(rd);
    EXPECT_FALSE(rd->read_all());
    // at the limit exactly the folder is decoded: its packed stream is short
    auto at = a->read(e, compress::limits{.max_size = first + 10});
    ASSERT_FALSE(at);
    EXPECT_EQ(at.error().code(), errc::corrupt);
    auto past = a->read(e, compress::limits{.max_size = first + 9});
    ASSERT_FALSE(past);
    EXPECT_EQ(past.error().code(), errc::too_large);
}

// compress-b 7: a zstd stream's buffer (twice the window and a block) held
// against max_memory whole: a window of 1.5 MiB under 3 MiB is too_large,
// 1 MiB is read; 576 MiB under the default 1 GiB is too_large (the old
// reader took 1.15 GB for it). In memory no window is made: both taken
// (quality-1 Q9, as libzstd's one-shot decoding)
TEST(CompressDecoderBounds_Tests, ZstdStreamBufferHeldAgainstTheMemoryLimit) {
    auto code = [](uint8_t descriptor, const compress::limits& l) -> optional<errc> {
        const std::string f = zstd_window_frame(descriptor);
        zstd::reader r(dribble{f, SIZE_MAX}, l);
        auto all = r.read_all();
        if (all) {
            EXPECT_TRUE(all->empty());
            return nullopt;
        }
        return r.last_error() ? optional<errc>(r.last_error()->code()) : optional<errc>(errc::io);
    };
    const compress::limits three{.max_memory = uint64_t(3) << 20};
    EXPECT_EQ(code(0x50, three), nullopt);             // 1 MiB: 2 MiB + 128 KiB
    EXPECT_EQ(code(0x54, three), errc::too_large);     // 1.5 MiB: 3 MiB + 128 KiB
    EXPECT_EQ(code(0x99, compress::limits{}), errc::too_large);   // 576 MiB
    // in memory, where no window is made, both taken
    EXPECT_TRUE(zstd::decompress(bytes(zstd_window_frame(0x50)), three));
    EXPECT_TRUE(zstd::decompress(bytes(zstd_window_frame(0x54)), three));
    EXPECT_TRUE(zstd::decompress(bytes(zstd_window_frame(0x99)), compress::limits{}));
}

// compress-b 8: a property of the archive past the header's end refuses the
// header (the old reader went on reading at the same place and took it)
TEST(CompressDecoderBounds_Tests, SevenZipArchivePropertyPastTheHeaderIsCorrupt) {
    const std::string past = sz_archive("", std::string("\x01\x02\x05\x7F\x00", 5));
    auto a = sevenzip::archive::from(bytes(past));
    ASSERT_FALSE(a);
    EXPECT_EQ(a.error().code(), errc::corrupt);
    // a property that fits: stepped over
    const std::string fits = sz_archive("", std::string("\x01\x02\x05\x01\x41\x00\x00", 7));
    auto b = sevenzip::archive::from(bytes(fits));
    ASSERT_TRUE(b) << message(b.error());
    EXPECT_EQ(b->entries().size(), 0u);
}

// compress-b 9: an xz block stops at the uncompressed size its header gives:
// a header saying 10 bytes over 256 KB of data is corrupt at once, in memory
// (not too_large past the limit first) and by a reader that hands out no
// more than those 10 bytes; the size it really has is read
TEST(CompressDecoderBounds_Tests, XzBlockStopsAtTheSizeItsHeaderGives) {
    const std::string data(256 << 10, '\0');
    const std::string plain = text(xz::compress(bytes(data)));
    const std::string exact = xz_declaring(plain, data.size());
    auto ok = xz::decompress(bytes(exact));
    ASSERT_TRUE(ok) << message(ok.error());
    EXPECT_TRUE(text(*ok) == data);
    xz::reader rd(dribble{exact, 4096});
    auto all = rd.read_all();
    ASSERT_TRUE(all);
    EXPECT_TRUE(text(*all) == data);
    for (uint64_t declared : {uint64_t(10), uint64_t(data.size() - 1)}) {
        const std::string lie = xz_declaring(plain, declared);
        // (a declared size past the limit is too_large before any decoding: 10 bytes under 64 KB)
        auto r = xz::decompress(bytes(lie), declared == 10 ? compress::limits{.max_size = 64 << 10} : compress::limits{});
        ASSERT_FALSE(r);
        EXPECT_EQ(r.error().code(), errc::corrupt) << declared;
        xz::reader rr(dribble{lie, SIZE_MAX});
        size_t got = 0;
        std::byte buf[4096];
        for (;;) {
            auto n = rr.read(buf);
            if (!n) {
                break;
            }
            ASSERT_NE(*n, 0u) << "the block read to its end";
            got += *n;
        }
        EXPECT_LE(got, declared);
        ASSERT_TRUE(rr.last_error());
        EXPECT_EQ(rr.last_error()->code(), errc::corrupt);
    }
}

// compress-b 10: a zstd match reaches the frame's window before its block
// (once the frame is that long), in memory and in a stream alike: 1000 and
// 1024 back from 1500 in a window of 1 KiB are read, 1025 and 1500 refused
// in both (the old decompress in memory took every one; its stream refused
// them only where the buffer had slid)
TEST(CompressDecoderBounds_Tests, ZstdMatchPastTheWindowRefusedInMemoryAndInAStream) {
    for (size_t offset : {size_t(1000), size_t(1024), size_t(1025), size_t(1500)}) {
        const auto [frame, expect] = zstd_far_match(offset);
        auto whole = zstd::decompress(bytes(frame));
        zstd::reader r(dribble{frame, 100});
        auto streamed = r.read_all();
        if (offset <= 1024) {
            ASSERT_TRUE(whole) << offset << ": " << message(whole.error());
            EXPECT_TRUE(text(*whole) == expect) << offset;
            ASSERT_TRUE(streamed) << offset;
            EXPECT_TRUE(text(*streamed) == expect) << offset;
        } else {
            ASSERT_FALSE(whole) << offset;
            EXPECT_EQ(whole.error().code(), errc::corrupt);
            EXPECT_NE(message(whole.error()).find("farther back than the frame's window"), std::string::npos) << message(whole.error());
            EXPECT_FALSE(streamed) << offset;
            ASSERT_TRUE(r.last_error());
            EXPECT_EQ(r.last_error()->code(), errc::corrupt);
        }
    }
}

// A zstd frame's content size is a hint in memory only as far as the
// frame's bytes make it (256 times them): a frame of 18 bytes saying 1 GiB
// (or 2^62 with no limit) is corrupt with no gigabyte set aside (the old
// decompress made the whole room first); data that compresses past that
// (zeros: RLE blocks) grows by doubling to its size, text gets it at once
TEST(CompressDecoderBounds_Tests, ZstdContentSizeIsNotSetAsideBeforeTheData) {
    auto frame = [](uint64_t content) {
        std::string f("\x28\xB5\x2F\xFD", 4);
        f += char(0xC0);   // a content size of 8 bytes, not one segment, no checksum
        f += char(0x00);   // a window of 1 KiB
        le(f, content, 8);
        f += std::string("\x01\x00\x00", 3);   // one empty last block
        return f;
    };
    const std::string claims = frame(uint64_t(1) << 30);
    auto work = [&] {
        auto r = zstd::decompress(bytes(claims));
        return !r && r.error().code() == errc::corrupt;
    };
    EXPECT_BOUNDED(Headroom, work);
    const std::string huge = frame(uint64_t(1) << 62);
    auto unlimited = [&] {
        auto r = zstd::decompress(bytes(huge), compress::limits{.max_size = UINT64_MAX});
        return !r && r.error().code() == errc::corrupt;
    };
    EXPECT_BOUNDED(Headroom, unlimited);
    // the limit still first: 1 GiB past a limit of 1 MiB
    EXPECT_EQ(zstd::decompress(bytes(claims), compress::limits{.max_size = 1 << 20}).error().code(), errc::too_large);
    const std::string zeros(size_t(8) << 20, '\0');
    auto z = zstd::compress(bytes(zeros));
    ASSERT_TRUE(zstd::content_size(z));
    auto back = zstd::decompress(z);
    ASSERT_TRUE(back) << message(back.error());
    EXPECT_TRUE(text(*back) == zeros);
    const std::string varied = pattern(300000);
    auto v = zstd::decompress(zstd::compress(bytes(varied)));
    ASSERT_TRUE(v);
    EXPECT_TRUE(text(*v) == varied);
}

// The memory a zstd frame's window takes, summed without wrapping: a
// single segment's window is its content size, and 2 * 2^63 wrapped to 0
// under max_memory = UINT64_MAX, so the check passed with a buffer of a
// block and the second block was decoded past it (final review). Now
// too_large in a stream; at the sum exactly, read. In memory, where no
// window is made, the frame is decoded and its 200 bytes differ from the
// size its header gives: corrupt (quality-1 Q9)
TEST(CompressDecoderBounds_Tests, ZstdWindowSumDoesNotWrap) {
    std::string f("\x28\xB5\x2F\xFD", 4);
    f += char(0xE0);   // one segment, a content size of 8 bytes: the window
    le(f, uint64_t(1) << 63, 8);
    const std::string data = pattern(100);
    le(f, uint64_t(data.size()) << 3, 3);
    f += data;
    le(f, (uint64_t(data.size()) << 3) | 1, 3);
    f += data;
    const compress::limits none{.max_size = UINT64_MAX, .max_memory = UINT64_MAX};
    auto whole = zstd::decompress(bytes(f), none);
    ASSERT_FALSE(whole);
    EXPECT_EQ(whole.error().code(), errc::corrupt);
    zstd::reader r(dribble{f, SIZE_MAX}, none);
    EXPECT_FALSE(r.read_all());
    ASSERT_TRUE(r.last_error());
    EXPECT_EQ(r.last_error()->code(), errc::too_large);
    // a window of 1 MiB: twice it, a block of 128 KiB and 32 bytes of slack
    const uint64_t exact = (uint64_t(2) << 20) + (uint64_t(128) << 10) + 32;
    for (uint64_t limit : {exact, exact - 1}) {
        const std::string w = zstd_window_frame(0x50);
        zstd::reader s(dribble{w, SIZE_MAX}, compress::limits{.max_memory = limit});
        auto all = s.read_all();
        EXPECT_EQ(bool(all), limit == exact) << limit;
        EXPECT_TRUE(zstd::decompress(bytes(w), compress::limits{.max_memory = limit})) << limit;   // no window in memory
    }
}

namespace {
    // A solid folder of Copy over 16 bytes that says 2^31 + 10 bytes: an
    // entry of 2^31, then one of 10 at the offset 2^31
    std::string sz_far_entry() {
        const uint64_t first = uint64_t(1) << 31;
        const SzFolder copy{{{std::string(1, '\0'), ""}}, {}, {first + 10}};
        return sz_archive(std::string(16, 'p'), sz_header(sz_streams({16}, {copy}, {{first, 10}}), 2));
    }
}

// compress-b 6 in the walk: an entry whose end in its folder passes max_size
// is not reached (the old walk decoded up to it inside the step); its reader
// fails too_large, and the entries after it in the folder alike
TEST(CompressDecoderBounds_Tests, SevenZipWalkDoesNotSkipToAnEntryPastTheLimit) {
    const std::string archive = sz_far_entry();
    auto a = sevenzip::archive::from(bytes(archive));
    ASSERT_TRUE(a) << message(a.error());
    const auto too_large = compress::make_error_code(errc::too_large);
    size_t n = 0;
    for (auto& [e, r] : a->walk()) {
        auto all = r.read_all();
        ASSERT_FALSE(all) << std::string(e.name.as_string_view());
        EXPECT_EQ(all.error().code(), too_large) << std::string(e.name.as_string_view());
        ++n;
    }
    EXPECT_EQ(n, 2u);
    // with no limit the walk reaches the entry: its folder's data is short
    size_t m = 0;
    for (auto& [e, r] : a->walk(compress::limits{.max_size = UINT64_MAX})) {
        auto all = r.read_all();
        ASSERT_FALSE(all);
        EXPECT_NE(all.error().code(), too_large) << std::string(e.name.as_string_view());
        ++m;
    }
    EXPECT_EQ(m, 2u);
}

// A 7z read sets aside the entry's size only as the data comes (64 KB first,
// doubling): an archive of some 150 bytes whose header says 1 GiB - 1 for its
// one entry is corrupt with no gigabyte taken (the old read made and zeroed
// the whole vector first, final review); an entry that is there is read whole
TEST(CompressDecoderBounds_Tests, SevenZipReadGrowsAsTheDataComes) {
    const SzFolder claims{{{std::string(1, '\0'), ""}}, {}, {(uint64_t(1) << 30) - 1}};
    const std::string archive = sz_archive(std::string(16, 'p'), sz_header(sz_streams({16}, {claims}), 1));
    auto work = [&] {
        auto a = sevenzip::archive::from(bytes(archive));
        if (!a) {
            return false;
        }
        auto r = a->read(a->entries()[0]);
        return !r && r.error().code() == errc::corrupt;
    };
    EXPECT_BOUNDED(Headroom, work);
    const std::string data = pattern(300000);   // past the first 64 KB: grown twice and more
    const SzFolder copy{{{std::string(1, '\0'), ""}}, {}, {data.size()}};
    // the archive's bytes kept while it is read: from() holds a view of them
    const std::string whole = sz_archive(data, sz_header(sz_streams({data.size()}, {copy}), 1));
    auto a = sevenzip::archive::from(bytes(whole));
    ASSERT_TRUE(a);
    auto r = a->read(a->entries()[0]);
    ASSERT_TRUE(r) << message(r.error());
    EXPECT_TRUE(text(*r) == data);
}
