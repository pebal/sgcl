//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// compress: the table of peer stores (package 1270, tests/common/peer_stores.h):
// a row for every store rules_lint G6 lists in compress, held to the lint's
// list by tests/tools/peer_stores_test.py. The stores an archive's bytes
// fill are read at n and at 4n units of the archive (folders, records,
// blocks, links): the work counted, the bytes per unit in Debug, the bound
// the limits or the archive's own size give.
#include <tests/compress/common.h>
#include <tests/common/peer_stores.h>

#include <filesystem>
#include <fstream>

namespace {
    using namespace compress_test;
    using peer_stores::source;
    namespace tar = sgcl::compress::tar;
    using xz = sgcl::compress::xz;
    namespace sevenzip = sgcl::compress::sevenzip;

    std::string held(const sgcl::io::buffer& b) {
        auto d = b.data();
        return std::string(reinterpret_cast<const char*>(d.data()), d.size());
    }

    // ---- 7z: n files, each a folder of its own (solid off): the header's
    // folders, their coders' binds and packed streams, the substreams' sizes
    // and checksums, a unit a file
    std::string sevenzip_of(size_t n) {
        sgcl::io::buffer out;
        sevenzip::writer w(out, sevenzip::options{.level = 1, .solid = false});
        for (size_t i = 0; i < n; ++i) {
            EXPECT_TRUE(w.add("f" + std::to_string(i), bytes("x")));
        }
        EXPECT_TRUE(w.close());
        return held(out);
    }

    size_t sevenzip_entries(const std::string& file) {
        auto a = sevenzip::archive::from(bytes(file));
        return a ? a->entries().size() : 0;
    }

    void sevenzip_header(const peer_stores::row& r) {
        // the bound: the entries a header may list, before its tables are made (limits::max_entries)
        const std::string file = sevenzip_of(400);
        auto refused = sevenzip::archive::from(bytes(file), compress::limits{.max_entries = 100});
        ASSERT_FALSE(refused);
        EXPECT_EQ(refused.error().code(), compress::errc::too_large);
        EXPECT_EQ(sevenzip_entries(file), 400u);
        peer_stores::work(r, sevenzip_of, sevenzip_entries, linearity::Options{.n = 500, .max_n = size_t(1) << 15});
        // Debug 2026-11-12: 601.3 B of peak and 683.1 B allocated a unit (n = 500 against 4n); the bound those
        // figures times 1.5 (the peak) and 1.25 (allocated), rounded up to 8
        peer_stores::memory(r, sevenzip_of, sevenzip_entries,
                            memory_linearity::Options{.n = 500, .peak_per_unit = 904, .allocated_per_unit = 856});
    }

    // ---- 7z: n files, each a folder of its own, walked: a folder decoder
    // a folder, made and let go of in turn, its nodes (a node a coder and a
    // packed stream) a store of each
    size_t sevenzip_walked(const std::string& file) {
        auto a = sevenzip::archive::from(bytes(file));
        if (!a) {
            return 0;
        }
        size_t got = 0;
        for (auto [e, r] : a->walk()) {
            auto all = r.read_all();
            got += all ? all->size() : 0;
        }
        return got;
    }

    void sevenzip_decoders(const peer_stores::row& r) {
        // the bound of one store: a folder's coders, MaxCoders (32), and its
        // inputs, MaxStreams (64), each a node at most once (a coder's output
        // is bound once, HeaderReader::_folder); the stores: a decoder a
        // folder at a time, the folders limits::max_entries (the header's
        // refusal is sevenzip_header's)
        EXPECT_EQ(sevenzip_walked(sevenzip_of(400)), 400u);   // a byte a file
        peer_stores::work(r, sevenzip_of, sevenzip_walked, linearity::Options{.n = 500, .max_n = size_t(1) << 15});
        // Debug 2026-11-16: 737.3 B of peak and 5 251.1 B allocated a unit (n = 500 against 4n; managed bytes:
        // the nodes are plain memory, their growth in the work); the bound those figures times 1.5 (the peak)
        // and 1.25 (allocated), rounded up to 8
        peer_stores::memory(r, sevenzip_of, sevenzip_walked,
                            memory_linearity::Options{.n = 500, .peak_per_unit = 1112, .allocated_per_unit = 6568});
    }

    // ---- tar: a pax header of n records, its entry's pax list
    std::string pax_entry(size_t n) {
        sgcl::io::buffer out;
        tar::writer w(out);
        tar::entry e;
        e.name = sgcl::string("a");
        for (size_t i = 0; i < n; ++i) {
            e.pax.push_back({sgcl::string("k" + std::to_string(i)), sgcl::string("v")});
        }
        EXPECT_TRUE(w.write_header(e));
        EXPECT_TRUE(w.close());
        return held(out);
    }

    size_t pax_read(const std::string& archive) {
        sgcl::io::buffer in;
        (void)in.write(bytes(archive));
        tar::reader rd(in);
        auto e = rd.next();
        return e && *e ? (*e)->pax.size() : 0;
    }

    void tar_pax(const peer_stores::row& r) {
        // the bound: a pax header of at most TarMaxSpecial (1 MiB), its records at least 6 bytes each
        EXPECT_EQ(pax_read(pax_entry(1000)), 1000u);
        peer_stores::work(r, pax_entry, pax_read, linearity::Options{.n = 2000, .max_n = size_t(1) << 16});
        // Debug 2026-11-12: 227.3 B of peak and 348.9 B allocated a unit (n = 2000 against 4n); the bound those
        // figures times 1.5 (the peak) and 1.25 (allocated), rounded up to 8
        peer_stores::memory(r, pax_entry, pax_read,
                            memory_linearity::Options{.n = 2000, .peak_per_unit = 344, .allocated_per_unit = 440});
    }

    // ---- tar: n global headers ('g'), each a record of a new key, then one
    // file: the archive's global records and their index
    std::string tar_block(const std::string& name, uint64_t size, char flag, const std::string& link = "") {
        std::string h(512, '\0');
        h.replace(0, name.size(), name);
        h.replace(157, link.size(), link);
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
        octal(148, 7, sum);
        return h;
    }

    std::string pax_record(const std::string& k, const std::string& v) {
        const std::string body = " " + k + "=" + v + "\n";
        size_t len = body.size() + 1;
        while (std::to_string(len).size() + body.size() != len) {
            ++len;
        }
        return std::to_string(len) + body;
    }

    std::string padded(std::string s) {
        s.resize((s.size() + 511) / 512 * 512, '\0');
        return s;
    }

    std::string tar_globals(size_t n) {
        std::string archive;
        for (size_t i = 0; i < n; ++i) {
            const std::string body = pax_record("g" + std::to_string(i), "v");
            archive += tar_block("pax", body.size(), 'g') + padded(body);
        }
        return archive + tar_block("f", 0, '0') + std::string(1024, '\0');
    }

    size_t globals_read(const std::string& archive) {
        sgcl::io::buffer in;
        (void)in.write(bytes(archive));
        tar::reader rd(in);
        auto e = rd.next();
        return e && *e ? (*e)->pax.size() : 0;
    }

    void tar_globals_check(const peer_stores::row& r) {
        // the bound: the copies held to TarGlobalCopyRatio (16) times the bytes read plus TarMaxSpecial
        EXPECT_EQ(globals_read(tar_globals(300)), 300u);
        peer_stores::work(r, tar_globals, globals_read, linearity::Options{.n = 500, .max_n = size_t(1) << 15});
        // a unit is 1 024 bytes of archive (a header block and a padded record); the library holds its copies to 16
        // times that
        // Debug 2026-11-12: 2 269.4 B of peak and 2 380.9 B allocated a unit (n = 500 against 4n); the bound those
        // figures times 1.5 (the peak) and 1.25 (allocated), rounded up to 8
        peer_stores::memory(r, tar_globals, globals_read,
                            memory_linearity::Options{.n = 500, .peak_per_unit = 3408, .allocated_per_unit = 2984});
    }

    // ---- xz: one stream of n blocks, the reader's records of them (its
    // index checked against them at the stream's end)
    void put_vli(std::string& o, uint64_t v) {
        while (v >= 0x80) {
            o += char(uint8_t(v) | 0x80);
            v >>= 7;
        }
        o += char(uint8_t(v));
    }

    uint64_t vli(const std::string& s, size_t& at) {
        uint64_t v = 0;
        for (int shift = 0; at < s.size(); shift += 7) {
            const uint8_t b = uint8_t(s[at++]);
            v |= uint64_t(b & 0x7f) << shift;
            if (!(b & 0x80)) {
                break;
            }
        }
        return v;
    }

    void le32(std::string& o, uint32_t v) {
        for (int i = 0; i < 4; ++i) {
            o += char(uint8_t(v >> (8 * i)));
        }
    }

    uint32_t crc_of(const std::string& s) {
        return uint32_t(::crc32(0, reinterpret_cast<const Bytef*>(s.data()), uInt(s.size())));
    }

    std::string xz_blocks(size_t n) {
        auto one = xz::compress(bytes("abc"));
        const std::string in(reinterpret_cast<const char*>(one.data()), one.size());
        const uint32_t backward = uint32_t(uint8_t(in[in.size() - 8])) | uint32_t(uint8_t(in[in.size() - 7])) << 8 |
                                  uint32_t(uint8_t(in[in.size() - 6])) << 16 | uint32_t(uint8_t(in[in.size() - 5])) << 24;
        const size_t index_at = in.size() - 12 - (size_t(backward) + 1) * 4;
        size_t i = index_at + 1;
        EXPECT_EQ(vli(in, i), 1u);   // one block
        const uint64_t unpadded = vli(in, i);
        const uint64_t uncompressed = vli(in, i);
        const std::string block = in.substr(12, index_at - 12);
        std::string out = in.substr(0, 12);
        for (size_t k = 0; k < n; ++k) {
            out += block;
        }
        std::string index(1, '\0');
        put_vli(index, n);
        for (size_t k = 0; k < n; ++k) {
            put_vli(index, unpadded);
            put_vli(index, uncompressed);
        }
        while (index.size() % 4) {
            index += '\0';
        }
        le32(index, crc_of(index));
        std::string tail;
        le32(tail, uint32_t(index.size() / 4 - 1));
        tail += in.substr(6, 2);   // the stream's flags
        std::string footer;
        le32(footer, crc_of(tail));
        return out + index + footer + tail + "YZ";
    }

    size_t xz_read(const std::string& stream) {
        sgcl::io::buffer in;
        (void)in.write(bytes(stream));
        xz::reader rd(in);
        auto all = rd.read_all();
        return all ? all->size() : 0;
    }

    void xz_records(const peer_stores::row& r) {
        // the bound: a record (16 B) a block, a block 12 B of the stream or more
        EXPECT_EQ(xz_read(xz_blocks(1000)), 3000u);
        peer_stores::work(r, xz_blocks, xz_read, linearity::Options{.n = 2000, .max_n = size_t(1) << 17});
        // a record of 16 B doubling, the 3 bytes of output a block and the stream read whole:
        // Debug 2026-11-12: 102.4 B of peak and 102.4 B allocated a unit (n = 2000 against 4n); the bound those
        // figures times 1.5 (the peak) and 1.25 (allocated), rounded up to 8
        peer_stores::memory(r, xz_blocks, xz_read,
                            memory_linearity::Options{.n = 2000, .peak_per_unit = 160, .allocated_per_unit = 128});
    }

    // ---- extraction: n symbolic links, each in a directory of its own, then a name outside the directory:
    // the first pass checks every entry and the chains of its links before
    // anything is written, so the links' tree is made whole and refused
    std::string links_then_outside(size_t n) {
        std::string archive;
        for (size_t i = 0; i < n; ++i) {
            archive += tar_block("d" + std::to_string(i) + "/l" + std::to_string(i), 0, '2', "t" + std::to_string(i));
        }
        return archive + tar_block("../outside", 0, '0') + std::string(1024, '\0');
    }

    void archive_links(const peer_stores::row& r) {
        sgcl_test::TempDir dir("peer-links");
        const std::string path = (dir.path() / "a.tar").string();
        const std::string into = (dir.path() / "out").string();
        std::filesystem::create_directory(into);
        auto make = [&](size_t n) {
            std::ofstream(path, std::ios::binary) << links_then_outside(n);
            return n;
        };
        auto extract = [&](size_t) {
            auto e = tar::extract(path, into);
            return !e;   // refused at the last entry
        };
        make(200);
        ASSERT_TRUE(extract(0));
        EXPECT_TRUE(std::filesystem::is_empty(into));   // nothing written: the first pass refused
        // the bound: the entries, limits::max_entries (1 000 000), checked as they come
        auto many = tar::extract(path, into, tar::options{.max_entries = 100});
        ASSERT_FALSE(many);
        EXPECT_EQ(many.error().code(), compress::errc::too_large);
        peer_stores::work(r, make, extract, linearity::Options{.n = 1000, .max_n = size_t(1) << 15});
        // Debug 2026-11-12: 237.3 B of peak and 378.9 B allocated a unit (n = 1000 against 4n); the bound those
        // figures times 1.5 (the peak) and 1.25 (allocated), rounded up to 8
        peer_stores::memory(r, make, extract,
                            memory_linearity::Options{.n = 1000, .peak_per_unit = 360, .allocated_per_unit = 480});
    }

    // ---- extraction: ONE link whose name has n parts (a pax path), then a
    // name outside the directory: the first pass splits the name into its parts
    std::string long_name_then_outside(size_t n) {
        std::string name;
        for (size_t i = 0; i < n; ++i) {
            name += (i ? "/p" : "p") + std::to_string(i % 10);
        }
        const std::string body = pax_record("path", name);
        return tar_block("pax", body.size(), 'x') + padded(body) + tar_block("l", 0, '2', "t") +
               tar_block("../outside", 0, '0') + std::string(1024, '\0');
    }

    void archive_name_parts(const peer_stores::row& r) {
        sgcl_test::TempDir dir("peer-parts");
        const std::string path = (dir.path() / "a.tar").string();
        const std::string into = (dir.path() / "out").string();
        std::filesystem::create_directory(into);
        auto make = [&](size_t n) {
            std::ofstream(path, std::ios::binary) << long_name_then_outside(n);
            return n;
        };
        auto extract = [&](size_t) {
            auto e = tar::extract(path, into);
            return !e;   // refused at the last entry
        };
        // the bound: one name's parts, the name's bytes; a pax header TarMaxSpecial (1 MiB) at most
        make(1000);
        ASSERT_TRUE(extract(0));
        EXPECT_TRUE(std::filesystem::is_empty(into));
        peer_stores::work(r, make, extract, linearity::Options{.n = 1000, .max_n = size_t(1) << 17});
        // Debug 2026-11-12: 122.2 B of peak and 185.7 B allocated a unit (n = 1000 against 4n); the bound those
        // figures times 1.5 (the peak) and 1.25 (allocated), rounded up to 8
        peer_stores::memory(r, make, extract,
                            memory_linearity::Options{.n = 1000, .peak_per_unit = 184, .allocated_per_unit = 240});
    }

    using peer_stores::grows;

    const peer_stores::row Rows[] = {
        // xz's filters of a block (src/compress/xz.cpp, block header): a two-bit count, four at most
        {"sgcl::compress::detail::FilterChain::_stages", source::format, grows::stores,
         "four stages: the block header's count of filters is two bits (xz file format 1.0.4, 3.1.2)",
         "one input, one reader", {}, {}},
        // the bzip2 encoder's move-to-front output of one block: the program's data
        {"sgcl::compress::detail::Bzip2Encoder::_mtf", source::program, grows::one_store,
         "one block, 900 000 bytes at most (the level's block size)", "the program's own data", {}, {}},
        // the tree of names and links of one extraction (an archive's entries) or of a writer's names
        {"sgcl::compress::detail::ArchiveLinks::_children", source::input, grows::one_store,
         "a node a directory the entries go through, the entries limits::max_entries (1 000 000) at most",
         "one archive, one extraction", {&archive_links}, {}},
        {"sgcl::compress::detail::ArchiveLinks::_links", source::input, grows::one_store,
         "a link an entry, limits::max_entries (1 000 000) at most", "one archive, one extraction", {&archive_links}, {}},
        {"sgcl::compress::detail::ArchiveLinks::_scratch_nodes", source::input, grows::one_store,
         "the parts of one name, the name's bytes at most", "one archive, one extraction", {&archive_name_parts}, {}},
        // a 7z header's folders and substreams
        {"sgcl::compress::detail::sevenzip_format::Folder::binds", source::input, grows::stores,
         "a folder's coders, MaxCoders (32) and MaxStreams (64), the folders limits::max_entries",
         "one archive, one reader", {}, {&sevenzip_header}},
        {"sgcl::compress::detail::sevenzip_format::Folder::packed", source::input, grows::stores,
         "a folder's streams, MaxStreams (64), the folders limits::max_entries", "one archive, one reader", {}, {&sevenzip_header}},
        {"sgcl::compress::detail::sevenzip_format::Streams::sub_sizes", source::input, grows::one_store,
         "a substream an entry, limits::max_entries (1 000 000)", "one archive, one reader", {&sevenzip_header}, {}},
        {"sgcl::compress::detail::sevenzip_format::Streams::sub_crc", source::input, grows::one_store,
         "a substream an entry, limits::max_entries (1 000 000)", "one archive, one reader", {&sevenzip_header}, {}},
        // a 7z folder decoder's nodes (sgcl/compress/detail/sevenzip_folder.h,
        // Decoder::_nodes): one decoder a folder, its nodes bounded by the
        // folder's coders and inputs, which the header's reader holds to
        // MaxCoders and MaxStreams; a folder bound in a cycle stops at
        // MaxCoders + 1 levels (Decoder::_build), the pack nodes of a level
        // MaxStreams at most
        {"sgcl::compress::detail::sevenzip_folder::Decoder::_nodes", source::input, grows::stores,
         "a node a coder and a packed input: MaxCoders (32) and MaxStreams (64) a folder (96 nodes; a cycle refused at "
         "33 levels, MaxStreams pack nodes a level), a decoder a folder at a time, the folders limits::max_entries",
         "one archive, one reader", {}, {&sevenzip_decoders}},
        // the 7z writer's records of the program's files
        {"sgcl::compress::detail::sevenzip_writing::FolderRecord::sizes", source::program, grows::stores,
         "a record a folder the program writes", "the program's own data", {}, {}},
        {"sgcl::compress::detail::sevenzip_writing::FolderRecord::crcs", source::program, grows::stores,
         "a record a folder the program writes", "the program's own data", {}, {}},
        {"sgcl::compress::sevenzip::detail::WriterState::_files", source::program, grows::one_store,
         "a record a file the program adds", "the program's own data", {}, {}},
        {"sgcl::compress::sevenzip::detail::WriterState::_folders", source::program, grows::one_store,
         "a record a folder the program writes", "the program's own data", {}, {}},
        // tar's pax records: an entry's and the archive's global ones
        {"sgcl::compress::tar::entry::pax", source::input, grows::one_store,
         "a pax header of TarMaxSpecial (1 MiB) at most, a record 6 bytes or more", "one archive, one reader",
         {&tar_pax}, {}},
        {"sgcl::compress::detail::TarGlobals::records", source::input, grows::one_store,
         "the copies TarGlobalCopyRatio (16) times the bytes read plus TarMaxSpecial (sgcl/compress/tar.h)",
         "one archive, one reader", {&tar_globals_check}, {}},
        {"sgcl::compress::detail::TarGlobals::index", source::input, grows::one_store,
         "a key a live record, the records' bound", "one archive, one reader", {&tar_globals_check}, {}},
        // the weak list of the readers a 7z or zip archive's keys reach: the program's readers
        {"sgcl::compress::detail::KeyHolders::_list", source::program, grows::one_store,
         "a reader the program opens, the dead ones dropped when the list doubles (src/compress/detail/key_holders.h)",
         "the program's own readers", {}, {}},
        // the writers' output kept until close: the program's entries
        {"sgcl::compress::detail::TarWriterState::_pending", source::program, grows::one_store,
         "the header of one entry the program writes", "the program's own data", {}, {}},
        {"sgcl::compress::zip::detail::WriterState::central", source::program, grows::one_store,
         "a central record an entry the program writes", "the program's own data", {}, {}},
        // the xz reader's records of a stream's blocks, checked against its index
        {"sgcl::compress::detail::XzReaderState::_records", source::input, grows::one_store,
         "a record (16 B) a block of the stream, a block 12 B of input or more (an 8-byte header, a byte of data, its "
         "padding); cleared at each stream's end",
         "one input, one reader", {&xz_records}, {}},
    };
}

PEER_STORES_TABLE(PeerStores_Compress, Rows);
