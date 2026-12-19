//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// A compound file read ([MS-CFB] v20240423): the header (2.2), the FAT
// through the DIFAT (2.3, 2.5), the directory (2.6) and the mini stream
// (2.4), every chain walked once with a bit a sector so that a sector in
// two chains or a chain that loops is refused (4.1), the directory's trees
// with an explicit stack and a bit an entry
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/family.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/encoding/compound_file.h>
#include <sgcl/encoding/error.h>
#include <sgcl/io/error.h>
#include <sgcl/io/family.h>
#include <sgcl/io/reader.h>
#include <src/encoding/compound_file_state.h>
#include <sgcl/core/unicode.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/io/file.h>

#include <algorithm>
#include <bit>
#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace sgcl::inline v1::encoding::detail {
    namespace {
        // One UTF-8 sequence of s at i: the code point, i moved past it;
        // false for a sequence that is not UTF-8 (overlong, a surrogate,
        // past U+10FFFF, cut)
        bool next_code_point(std::string_view s, size_t& i, char32_t& c) noexcept {
            unsigned char b = static_cast<unsigned char>(s[i]);
            if (b < 0x80) {
                c = b;
                ++i;
                return true;
            }
            size_t n = b >= 0xF0 ? 4 : b >= 0xE0 ? 3 : b >= 0xC2 ? 2 : 0;
            if (n == 0 || b > 0xF4 || i + n > s.size()) {
                return false;
            }
            char32_t v = b & (0x7F >> n);
            for (size_t k = 1; k < n; ++k) {
                unsigned char t = static_cast<unsigned char>(s[i + k]);
                if ((t & 0xC0) != 0x80) {
                    return false;
                }
                v = (v << 6) | (t & 0x3F);
            }
            if ((n == 3 && v < 0x800) || (n == 4 && (v < 0x10000 || v > 0x10FFFF)) || (v >= 0xD800 && v <= 0xDFFF)) {
                return false;
            }
            c = v;
            i += n;
            return true;
        }

        // The simple uppercase of a UTF-16 unit (2.6.4: a surrogate is never uppercased)
        SGCL_INLINE_HOT char16_t upper_unit(char16_t u) noexcept {
            if (u < 0x80) {
                return u >= 'a' && u <= 'z' ? char16_t(u - 32) : u;
            }
            if (u >= 0xD800 && u <= 0xDFFF) {
                return u;
            }
            char32_t r = sgcl::unicode::to_upper(char32_t(u));
            return r <= 0xFFFF ? char16_t(r) : u;
        }

        int compare_names(std::string_view a, std::string_view b, bool& bad) noexcept {
            char16_t x[CfbMaxNameUnits + 2], y[CfbMaxNameUnits + 2];
            size_t n = cfb_units(a, x, CfbMaxNameUnits + 1);
            size_t m = cfb_units(b, y, CfbMaxNameUnits + 1);
            if (n == SIZE_MAX || m == SIZE_MAX) {
                bad = true;
                return n == m ? 0 : n == SIZE_MAX ? 1 : -1;
            }
            if (n != m) {
                return n < m ? -1 : 1;
            }
            size_t k = std::min(n, CfbMaxNameUnits + 1);
            for (size_t i = 0; i < k; ++i) {
                char16_t p = upper_unit(x[i]), q = upper_unit(y[i]);
                if (p != q) {
                    return p < q ? -1 : 1;
                }
            }
            if (n > k) {
                // names past 32 units (a path asked for, never one read): the rest as it is
                return a < b ? -1 : a > b ? 1 : 0;
            }
            return 0;
        }
    }

    size_t cfb_units(std::string_view name, char16_t* out, size_t room) noexcept {
        size_t n = 0, i = 0;
        while (i < name.size()) {
            char32_t c;
            if (!next_code_point(name, i, c)) {
                return SIZE_MAX;
            }
            if (c >= 0x10000) {
                if (n < room) {
                    out[n] = char16_t(0xD800 + ((c - 0x10000) >> 10));
                }
                ++n;
                if (n < room) {
                    out[n] = char16_t(0xDC00 + ((c - 0x10000) & 0x3FF));
                }
                ++n;
            } else {
                if (n < room) {
                    out[n] = char16_t(c);
                }
                ++n;
            }
        }
        return n;
    }

    int cfb_compare(std::string_view a, std::string_view b, bool& bad) noexcept {
        for (;;) {
            size_t i = a.find('/'), j = b.find('/');
            std::string_view x = a.substr(0, i), y = b.substr(0, j);
            if (int c = compare_names(x, y, bad); c != 0) {
                return c;
            }
            bool a_end = i == std::string_view::npos, b_end = j == std::string_view::npos;
            if (a_end || b_end) {
                return a_end == b_end ? 0 : a_end ? -1 : 1;
            }
            a.remove_prefix(i + 1);
            b.remove_prefix(j + 1);
        }
    }

    bool cfb_read(const CfbData& s, uint64_t offset, byte* out, size_t n, error& e) noexcept {
        size_t have = offset >= s.file_size ? 0 : size_t(std::min<uint64_t>(n, s.file_size - offset));
        if (have) {
            if (s.file) {
                size_t done = 0;
                while (done < have) {
                    auto r = s.file->read_at(span<byte>(out + done, have - done), offset + done);
                    if (!r) {
                        e = error(r.error(), offset + done);
                        return false;
                    }
                    if (*r == 0) {
                        // the file shrank since it was opened: no byte of it
                        // is made up
                        e = error(errc::unexpected_end, offset + done, string("compound file: the file ended before a sector it held when opened"));
                        return false;
                    }
                    done += *r;
                }
            } else {
                sgcl::detail::copy_bytes(out, s.memory.data() + offset, have);
            }
        }
        if (have < n) {
            // opening refused every sector a table or a stream needs past
            // the file's end: a read reaching it is never answered with zeros
            e = error(errc::unexpected_end, offset + have, string("compound file: a read past the end of the file"));
            return false;
        }
        return true;
    }
}

namespace sgcl::inline v1::encoding {
    namespace {
        using detail::CfbDifSect;
        using detail::CfbEndOfChain;
        using detail::CfbFatSect;
        using detail::CfbFree;
        using detail::CfbMaxRegular;
        using detail::CfbMiniCutoff;
        using detail::CfbMiniSector;
        using detail::CfbNoStream;

        SGCL_INLINE_HOT uint16_t le16(const byte* p) noexcept {
            return uint16_t(uint8_t(p[0]) | uint8_t(p[1]) << 8);
        }

        SGCL_INLINE_HOT uint32_t le32(const byte* p) noexcept {
            return uint32_t(uint8_t(p[0])) | uint32_t(uint8_t(p[1])) << 8 | uint32_t(uint8_t(p[2])) << 16 | uint32_t(uint8_t(p[3])) << 24;
        }

        SGCL_INLINE_HOT uint64_t le64(const byte* p) noexcept {
            return uint64_t(le32(p)) | uint64_t(le32(p + 4)) << 32;
        }

        error fail(errc c, uint64_t at, const char* words) {
            return error(c, at, string(std::string("compound file: ") + words));
        }

        // A bit a sector (or a mini sector): which chain took it
        struct Owned {
            std::vector<uint64_t> bits;

            explicit Owned(uint64_t n)
            : bits(size_t((n + 63) / 64)) {
            }

            // false when the sector was taken before
            SGCL_INLINE_HOT bool take(uint32_t s) noexcept {
                uint64_t& w = bits[s >> 6];
                uint64_t m = uint64_t(1) << (s & 63);
                if (w & m) {
                    return false;
                }
                w |= m;
                return true;
            }
        };

        // A slot of the directory as read
        struct Slot {
            uint32_t left = CfbNoStream;
            uint32_t right = CfbNoStream;
            uint32_t child = CfbNoStream;
            uint32_t start = 0;
            uint64_t size = 0;
            uint8_t type = 0;
            uint16_t name_bytes = 0;
            char16_t name[32] = {};
        };

        // An entry reached from the root: its slot, its storage's entry, its path
        struct Reached {
            uint32_t slot;
            uint32_t parent;     // UINT32_MAX: the root's
            size_t name_at;      // in the names' UTF-8 text
            size_t name_size;
            size_t path_size;
        };

        class Parser {
        public:
            explicit Parser(detail::CfbData& s) noexcept
            : _s(s) {
            }

            expected<void, error> run();

        private:
            detail::CfbData& _s;
            uint32_t _sector_size = 512;
            uint64_t _sector_base = 512;   // the offset of sector 0
            uint32_t _partial = UINT32_MAX;   // the last sector, when the file ends inside it
            uint64_t _tail = 0;               // the bytes of it the file holds

            uint64_t _offset(uint32_t sector) const noexcept {
                return _sector_base + uint64_t(sector) * _sector_size;
            }

            // The sectors of a chain of the FAT from start into out (when
            // given), each taken in owned: a sector past the file, a
            // special number inside the chain, one taken before (another
            // chain or this one again) refused. The file's last sector,
            // when the file ends inside it (_partial), is refused in a
            // table's chain (partial_at null: a table is read whole); in a
            // stream's, its place in the chain goes to *partial_at
            // (UINT64_MAX when the chain has none), for the stream's size to
            // be held to the bytes the file holds
            expected<uint64_t, error> _chain(uint32_t start, Owned& owned, std::vector<uint32_t>* out, const char* what, uint64_t* partial_at = nullptr);

            // The bytes of a chain of n sectors the file holds, the partial
            // sector at partial_at (UINT64_MAX: none) counting its bytes alone
            uint64_t _held(uint64_t n, uint64_t partial_at) const noexcept {
                return partial_at == UINT64_MAX ? n << _s.shift : (partial_at << _s.shift) + _tail;
            }

            // Whole sectors (the list) read into one buffer
            expected<void, error> _read_sectors(const std::vector<uint32_t>& list, std::vector<byte>& out);
        };

        expected<uint64_t, error> Parser::_chain(uint32_t start, Owned& owned, std::vector<uint32_t>* out, const char* what, uint64_t* partial_at) {
            uint64_t n = 0;
            if (partial_at) {
                *partial_at = UINT64_MAX;
            }
            uint32_t s = start;
            while (s != CfbEndOfChain) {
                if (s > CfbMaxRegular) {
                    return unexpected<error>(fail(errc::syntax, 0, (std::string("a reserved sector number inside the chain of ") + what).c_str()));
                }
                if (s >= _s.sectors || s >= _s.fat.size()) {
                    return unexpected<error>(fail(errc::unexpected_end, _offset(s), (std::string("a sector past the end of the file in the chain of ") + what).c_str()));
                }
                if (!owned.take(s)) {
                    return unexpected<error>(fail(errc::syntax, _offset(s), (std::string("a sector in two chains, or a chain that loops: ") + what).c_str()));
                }
                if (s == _partial) {
                    if (!partial_at) {
                        return unexpected<error>(fail(errc::unexpected_end, _offset(s), (std::string("a sector the file ends inside in the chain of ") + what).c_str()));
                    }
                    *partial_at = n;
                }
                if (out) {
                    out->push_back(s);
                }
                ++n;
                s = _s.fat[s];
            }
            return n;
        }

        expected<void, error> Parser::_read_sectors(const std::vector<uint32_t>& list, std::vector<byte>& out) {
            out.resize(list.size() * size_t(_sector_size));
            size_t i = 0;
            while (i < list.size()) {
                // a run of sectors that follow each other: one read
                size_t j = i + 1;
                while (j < list.size() && list[j] == list[j - 1] + 1 && j - i < 256) {
                    ++j;
                }
                error e;
                if (!detail::cfb_read(_s, _offset(list[i]), out.data() + i * _sector_size, (j - i) * _sector_size, e)) {
                    return unexpected<error>(e);
                }
                i = j;
            }
            return {};
        }

        expected<void, error> Parser::run() {
            byte head[512];
            if (_s.file_size < 512) {
                return unexpected<error>(fail(errc::unexpected_end, 0, "shorter than its header"));
            }
            error e;
            if (!detail::cfb_read(_s, 0, head, 512, e)) {
                return unexpected<error>(e);
            }
            static const uint8_t Magic[8] = {0xD0, 0xCF, 0x11, 0xE0, 0xA1, 0xB1, 0x1A, 0xE1};
            if (std::memcmp(head, Magic, 8) != 0) {
                return unexpected<error>(fail(errc::syntax, 0, "no compound file signature"));
            }
            uint16_t major = le16(head + 0x1A), order = le16(head + 0x1C), shift = le16(head + 0x1E), mini_shift = le16(head + 0x20);
            if (order != 0xFFFE) {
                return unexpected<error>(fail(errc::syntax, 0x1C, "a byte order mark other than 0xFFFE"));
            }
            if (!((major == 3 && shift == 9) || (major == 4 && shift == 12))) {
                return unexpected<error>(fail(errc::syntax, 0x1A, "a version other than 3 with 512-byte sectors or 4 with 4096-byte sectors"));
            }
            if (mini_shift != 6 || le32(head + 0x38) != CfbMiniCutoff) {
                return unexpected<error>(fail(errc::syntax, 0x20, "a mini sector other than 64 bytes or a mini stream cutoff other than 4096"));
            }
            _s.shift = shift;
            _sector_size = uint32_t(1) << shift;
            _sector_base = _sector_size;
            bool v3 = major == 3;
            if (_s.file_size <= _sector_base) {
                return unexpected<error>(fail(errc::unexpected_end, 0, "no sector after the header"));
            }
            uint64_t sectors = (_s.file_size - _sector_base + _sector_size - 1) >> shift;
            if (sectors > CfbMaxRegular) {
                return unexpected<error>(fail(errc::limit_exceeded, 0, "more sectors than the format numbers"));
            }
            _s.sectors = uint32_t(sectors);
            _tail = (_s.file_size - _sector_base) & (_sector_size - 1);
            _partial = _tail ? _s.sectors - 1 : UINT32_MAX;
            uint32_t fat_count = le32(head + 0x2C), dir_start = le32(head + 0x30), mini_fat_start = le32(head + 0x3C);
            uint32_t difat_start = le32(head + 0x44), difat_count = le32(head + 0x48);
            // a count the header declares is believed only as far as the file holds sectors for it
            if (fat_count == 0 || fat_count > _s.sectors || difat_count > _s.sectors) {
                return unexpected<error>(fail(errc::syntax, 0x2C, "a count of FAT or DIFAT sectors the file cannot hold"));
            }
            Owned owned(_s.sectors);
            // the FAT's sectors: the header's 109, then the DIFAT chain (2.5)
            std::vector<uint32_t> fat_sectors;
            fat_sectors.reserve(fat_count);
            for (uint32_t i = 0; i < 109 && fat_sectors.size() < fat_count; ++i) {
                fat_sectors.push_back(le32(head + 0x4C + 4 * i));
            }
            uint32_t per_difat = _sector_size / 4 - 1;
            uint32_t d = difat_start;
            std::vector<byte> buf(_sector_size);
            uint32_t difat_seen = 0;
            while (fat_sectors.size() < fat_count) {
                if (d > CfbMaxRegular || d >= _s.sectors) {
                    return unexpected<error>(fail(errc::syntax, 0x44, "the DIFAT ends before the FAT's sectors"));
                }
                if (++difat_seen > difat_count || !owned.take(d)) {
                    return unexpected<error>(fail(errc::syntax, _offset(d), "a DIFAT chain longer than its count, or one that loops"));
                }
                if (d == _partial) {
                    return unexpected<error>(fail(errc::unexpected_end, _offset(d), "a DIFAT sector the file ends inside"));
                }
                if (!detail::cfb_read(_s, _offset(d), buf.data(), _sector_size, e)) {
                    return unexpected<error>(e);
                }
                for (uint32_t i = 0; i < per_difat && fat_sectors.size() < fat_count; ++i) {
                    fat_sectors.push_back(le32(buf.data() + 4 * i));
                }
                d = le32(buf.data() + 4 * per_difat);
            }
            for (uint32_t f : fat_sectors) {
                if (f >= _s.sectors) {
                    return unexpected<error>(fail(errc::unexpected_end, 0x4C, "a FAT sector past the end of the file"));
                }
                if (!owned.take(f)) {
                    return unexpected<error>(fail(errc::syntax, _offset(f), "a FAT sector named twice or shared with the DIFAT"));
                }
                if (f == _partial) {
                    return unexpected<error>(fail(errc::unexpected_end, _offset(f), "a FAT sector the file ends inside"));
                }
            }
            // the FAT, read into its table (little-endian on disk, 1.3.6 of
            // MS-OFFCRYPTO: the words as they are here); only its entries for
            // the file's sectors are kept (the rest MUST be free, 2.3)
            {
                // a FAT sector past those of the file's sectors holds only free
                // entries: not read (a header that names as many FAT sectors as
                // the file has costs no table of the file's size)
                uint32_t per = _sector_size / 4;
                size_t needed = std::min<size_t>(fat_sectors.size(), (size_t(_s.sectors) + per - 1) / per);
                _s.fat.resize(needed * per);
                size_t i = 0;
                while (i < needed) {
                    size_t j = i + 1;
                    while (j < needed && fat_sectors[j] == fat_sectors[j - 1] + 1 && j - i < 256) {
                        ++j;
                    }
                    if (!detail::cfb_read(_s, _offset(fat_sectors[i]), reinterpret_cast<byte*>(_s.fat.data() + i * per), (j - i) * _sector_size, e)) {
                        return unexpected<error>(e);
                    }
                    i = j;
                }
                if constexpr (std::endian::native == std::endian::big) {
                    for (auto& v : _s.fat) {
                        v = le32(reinterpret_cast<const byte*>(&v));
                    }
                }
                if (_s.fat.size() > _s.sectors) {
                    _s.fat.resize(_s.sectors);
                }
            }
            // the directory (2.6)
            std::vector<uint32_t> dir_sectors;
            if (auto r = _chain(dir_start, owned, &dir_sectors, "the directory"); !r) {
                return unexpected<error>(r.error());
            }
            if (dir_sectors.empty()) {
                return unexpected<error>(fail(errc::syntax, 0x30, "no directory"));
            }
            std::vector<byte> dir;
            if (auto r = _read_sectors(dir_sectors, dir); !r) {
                return r;
            }
            size_t slots = dir.size() / 128;
            if (slots > CfbMaxRegular) {
                return unexpected<error>(fail(errc::limit_exceeded, 0, "more directory entries than the format numbers"));
            }
            auto slot_at = [&](uint32_t i) {
                const byte* p = dir.data() + size_t(i) * 128;
                Slot s;
                s.name_bytes = le16(p + 0x40);
                s.type = uint8_t(p[0x42]);
                s.left = le32(p + 0x44);
                s.right = le32(p + 0x48);
                s.child = le32(p + 0x4C);
                s.start = le32(p + 0x74);
                s.size = le64(p + 0x78);
                if (v3) {
                    s.size &= 0xFFFFFFFFu;   // 2.6.3: an uninitialized high word accepted
                }
                for (size_t k = 0; k < 32; ++k) {
                    s.name[k] = char16_t(le16(p + 2 * k));
                }
                return s;
            };
            Slot root = slot_at(0);
            if (root.type != 5) {
                return unexpected<error>(fail(errc::syntax, _offset(dir_sectors[0]), "the directory's first entry is not the root"));
            }
            // the mini FAT and the mini stream (2.4, 2.6.2)
            std::vector<uint32_t> mini_fat_sectors;
            if (auto r = _chain(mini_fat_start, owned, &mini_fat_sectors, "the mini FAT"); !r) {
                return unexpected<error>(r.error());
            }
            _s.mini_size = root.size;
            uint64_t mini_held = 0;   // the mini stream's bytes the file holds
            if (_s.mini_size > 0) {
                std::vector<uint32_t> mini_sectors;
                uint64_t partial_at;
                auto r = _chain(root.start, owned, &mini_sectors, "the mini stream", &partial_at);
                if (!r) {
                    return unexpected<error>(r.error());
                }
                _s.mini_sectors.assign(mini_sectors.begin(), mini_sectors.end());
                // the size checked against the chain's bytes, which the file holds,
                // before any rounding (a version 4 size is 64 bits: one near 2^64
                // rounded up would wrap)
                if (_s.mini_size > *r << shift) {
                    return unexpected<error>(fail(errc::unexpected_end, 0, "a mini stream longer than its chain"));
                }
                mini_held = _held(*r, partial_at);
                if (_s.mini_size > mini_held) {
                    return unexpected<error>(fail(errc::unexpected_end, 0, "a mini stream past the end of the file"));
                }
                std::vector<byte> raw;
                if (auto rr = _read_sectors(mini_fat_sectors, raw); !rr) {
                    return rr;
                }
                uint64_t minis = (_s.mini_size + CfbMiniSector - 1) / CfbMiniSector;
                size_t entries = size_t(std::min<uint64_t>(raw.size() / 4, minis));
                _s.mini_fat.resize(entries);
                for (size_t i = 0; i < entries; ++i) {
                    _s.mini_fat[i] = le32(raw.data() + 4 * i);
                }
            }
            Owned mini_owned(_s.mini_fat.size());
            // the trees: each storage's children a tree of siblings (2.6.4),
            // walked with an explicit stack, an entry reached twice refused
            std::vector<uint64_t> visited((slots + 63) / 64);
            visited[0] |= 1;
            std::vector<Reached> reached;
            std::string names;
            struct Frame {
                uint32_t slot;
                uint32_t parent;
            };
            std::vector<Frame> stack;
            if (root.child != CfbNoStream) {
                stack.push_back({root.child, UINT32_MAX});
            }
            uint64_t path_bytes = 0;
            // the paths' text together: a few times the directory's bytes
            // (a name is at most 93 bytes of UTF-8 in an entry of 128)
            uint64_t path_budget = uint64_t(dir.size()) * 4 + (uint64_t(1) << 16);
            while (!stack.empty()) {
                Frame f = stack.back();
                stack.pop_back();
                if (f.slot >= slots) {
                    return unexpected<error>(fail(errc::syntax, 0, "a sibling or child past the directory"));
                }
                uint64_t& w = visited[f.slot >> 6];
                uint64_t m = uint64_t(1) << (f.slot & 63);
                if (w & m) {
                    return unexpected<error>(fail(errc::syntax, 0, "a directory entry reached twice: a cycle, or an entry of two storages"));
                }
                w |= m;
                Slot s = slot_at(f.slot);
                if (s.type != 1 && s.type != 2) {
                    return unexpected<error>(fail(errc::syntax, 0, "a free entry or a second root inside a storage's tree"));
                }
                if (reached.size() >= _s.lim.max_entries) {
                    return unexpected<error>(fail(errc::limit_exceeded, 0, "more storages and streams than limits::max_entries"));
                }
                if (s.name_bytes < 4 || s.name_bytes > 64 || (s.name_bytes & 1) || s.name[s.name_bytes / 2 - 1] != 0) {
                    return unexpected<error>(fail(errc::syntax, 0, "a name's length that is not that of a name with its terminator"));
                }
                // the name as UTF-8
                size_t at = names.size();
                size_t units = s.name_bytes / 2 - 1;
                for (size_t k = 0; k < units; ++k) {
                    char32_t c = s.name[k];
                    if (c == 0 || c == '/' || c == '\\' || c == ':' || c == '!') {
                        return unexpected<error>(fail(errc::syntax, 0, "a name with NUL, '/', '\\', ':' or '!'"));
                    }
                    if (c >= 0xD800 && c <= 0xDBFF && k + 1 < units && s.name[k + 1] >= 0xDC00 && s.name[k + 1] <= 0xDFFF) {
                        c = 0x10000 + ((c - 0xD800) << 10) + (s.name[k + 1] - 0xDC00);
                        ++k;
                    } else if (c >= 0xD800 && c <= 0xDFFF) {
                        return unexpected<error>(fail(errc::syntax, 0, "a name with a lone surrogate"));
                    }
                    if (c < 0x80) {
                        names += char(c);
                    } else if (c < 0x800) {
                        names += char(0xC0 | (c >> 6));
                        names += char(0x80 | (c & 0x3F));
                    } else if (c < 0x10000) {
                        names += char(0xE0 | (c >> 12));
                        names += char(0x80 | ((c >> 6) & 0x3F));
                        names += char(0x80 | (c & 0x3F));
                    } else {
                        names += char(0xF0 | (c >> 18));
                        names += char(0x80 | ((c >> 12) & 0x3F));
                        names += char(0x80 | ((c >> 6) & 0x3F));
                        names += char(0x80 | (c & 0x3F));
                    }
                }
                size_t name_size = names.size() - at;
                size_t path_size = f.parent == UINT32_MAX ? name_size : reached[f.parent].path_size + 1 + name_size;
                path_bytes += path_size;
                if (path_bytes > path_budget) {
                    return unexpected<error>(fail(errc::limit_exceeded, 0, "storages nested deeper than their entries' bytes allow"));
                }
                uint32_t index = uint32_t(reached.size());
                reached.push_back({f.slot, f.parent, at, name_size, path_size});
                if (s.left != CfbNoStream) {
                    stack.push_back({s.left, f.parent});
                }
                if (s.right != CfbNoStream) {
                    stack.push_back({s.right, f.parent});
                }
                if (s.type == 1 && s.child != CfbNoStream) {
                    stack.push_back({s.child, index});
                }
            }
            // each stream's chain: as long as its size at least, its sectors its own
            std::vector<detail::CfbStream> streams(reached.size());
            for (size_t i = 0; i < reached.size(); ++i) {
                Slot s = slot_at(reached[i].slot);
                auto& st = streams[i];
                if (s.type == 1) {
                    st.storage = true;
                    continue;
                }
                st.size = s.size;
                st.start = s.start;
                if (s.size == 0) {
                    continue;
                }
                // a size past the file's bytes refused before any rounding (a
                // version 4 size near 2^64 rounded up to sectors would wrap)
                if (s.size > uint64_t(_s.sectors) << shift) {
                    return unexpected<error>(fail(errc::unexpected_end, 0, "a stream larger than the file"));
                }
                if (s.size < CfbMiniCutoff) {
                    st.mini = true;
                    uint64_t need = (s.size + CfbMiniSector - 1) / CfbMiniSector, n = 0;
                    uint32_t m = s.start;
                    while (m != CfbEndOfChain) {
                        if (m >= _s.mini_fat.size()) {
                            return unexpected<error>(fail(errc::unexpected_end, 0, "a mini sector past the mini stream"));
                        }
                        if (!mini_owned.take(m)) {
                            return unexpected<error>(fail(errc::syntax, 0, "a mini sector in two chains, or a mini chain that loops"));
                        }
                        // the bytes the stream reads of this mini sector, which
                        // the file holds (the mini stream's end may lie in the
                        // file's last sector)
                        if (n < need) {
                            uint64_t used = std::min<uint64_t>(CfbMiniSector, s.size - n * CfbMiniSector);
                            if (uint64_t(m) * CfbMiniSector + used > mini_held) {
                                return unexpected<error>(fail(errc::unexpected_end, 0, "a stream past the end of the file"));
                            }
                        }
                        ++n;
                        m = _s.mini_fat[m];
                    }
                    if (n < need) {
                        return unexpected<error>(fail(errc::unexpected_end, 0, "a stream longer than its mini chain"));
                    }
                } else {
                    uint64_t partial_at;
                    auto n = _chain(s.start, owned, nullptr, "a stream", &partial_at);
                    if (!n) {
                        return unexpected<error>(n.error());
                    }
                    if (s.size > *n << shift) {
                        return unexpected<error>(fail(errc::unexpected_end, 0, "a stream longer than its chain"));
                    }
                    // the file may end inside the stream's last sector past
                    // its size (padding), never before
                    if (partial_at != UINT64_MAX && s.size > _held(partial_at + 1, partial_at)) {
                        return unexpected<error>(fail(errc::unexpected_end, 0, "a stream past the end of the file"));
                    }
                }
            }
            // the paths, then the entries in the format's order of paths
            std::vector<std::string> paths(reached.size());
            for (size_t i = 0; i < reached.size(); ++i) {
                const auto& r = reached[i];
                std::string& p = paths[i];
                p.reserve(r.path_size);
                if (r.parent != UINT32_MAX) {
                    p = paths[r.parent];
                    p += '/';
                }
                p.append(names, r.name_at, r.name_size);
            }
            std::string().swap(names);
            std::vector<uint32_t> sorted(reached.size());
            for (uint32_t i = 0; i < sorted.size(); ++i) {
                sorted[i] = i;
            }
            bool bad = false;
            std::sort(sorted.begin(), sorted.end(), [&](uint32_t a, uint32_t b) {
                return detail::cfb_compare(paths[a], paths[b], bad) < 0;
            });
            for (size_t i = 1; i < sorted.size(); ++i) {
                if (detail::cfb_compare(paths[sorted[i - 1]], paths[sorted[i]], bad) == 0) {
                    return unexpected<error>(fail(errc::syntax, 0, "two entries of one name in a storage"));
                }
            }
            // the entries' vector's buffer taken over, the entries dying with
            // it: a slice entries() gave outlives the file (DESIGN 1069)
            vector<compound_file::entry> entries;
            entries.reserve(sorted.size());
            _s.streams.reserve(sorted.size());
            for (uint32_t i : sorted) {
                compound_file::entry en;
                en.path = string(paths[i]);
                en.storage = streams[i].storage;
                en.size = streams[i].size;
                entries.push_back(std::move(en));
                _s.streams.push_back(streams[i]);
            }
            _s.entries = sgcl::detail::VectorRelease::release(entries);
            return {};
        }

        // A stream read a few sectors at a time
        class StreamReader {
        public:
            using families = sgcl::families<io::family::reader>;

            StreamReader(const tracked_ptr<detail::CfbData>& s, const detail::CfbStream& st) noexcept
            : _s(s), _st(st), _next(st.start) {
            }

            expected<size_t, io::error> read(span<byte> b) {
                size_t want = size_t(std::min<uint64_t>(b.size(), _st.size - _done));
                size_t got = 0;
                const auto& s = *_s;
                uint32_t sector_size = uint32_t(1) << s.shift;
                while (got < want) {
                    size_t n;
                    uint64_t offset;
                    if (_st.mini) {
                        // a mini sector: 64 bytes of the mini stream (the chain was
                        // checked at open; a stop here is a net, never an index past)
                        uint32_t m = _next;
                        uint64_t at = uint64_t(m) * CfbMiniSector + _within;
                        if (m >= s.mini_fat.size() || (at >> s.shift) >= s.mini_sectors.size()) {
                            return unexpected<io::error>(io::error(std::make_error_code(std::errc::io_error), "read", "compound file: a mini chain ends early"));
                        }
                        uint32_t host = s.mini_sectors[size_t(at >> s.shift)];
                        offset = (uint64_t(host) + 1) * sector_size + (at & (sector_size - 1));
                        n = std::min<size_t>(want - got, CfbMiniSector - _within);
                        _within += uint32_t(n);
                        if (_within == CfbMiniSector) {
                            _within = 0;
                            _next = s.mini_fat[m];
                        }
                    } else {
                        // a run of sectors that follow each other, read at once
                        uint32_t first = _next;
                        if (first > CfbMaxRegular || first >= s.fat.size()) {
                            return unexpected<io::error>(io::error(std::make_error_code(std::errc::io_error), "read", "compound file: a chain ends early"));
                        }
                        offset = (uint64_t(first) + 1) * sector_size + _within;
                        uint64_t room = sector_size - _within;
                        uint32_t last = first;
                        while (room < want - got && s.fat[last] == last + 1 && last + 1 < s.fat.size()) {
                            last = last + 1;
                            room += sector_size;
                        }
                        n = size_t(std::min<uint64_t>(want - got, room));
                        uint64_t end = _within + n;
                        uint32_t whole = uint32_t(end >> s.shift);
                        for (uint32_t k = 0; k < whole && _next < s.fat.size(); ++k) {
                            _next = s.fat[_next];
                        }
                        _within = uint32_t(end & (sector_size - 1));
                    }
                    error e;
                    if (!detail::cfb_read(s, offset, b.data() + got, n, e)) {
                        return unexpected<io::error>(e.io_error() ? *e.io_error() : io::error(std::make_error_code(std::errc::io_error), "read", "compound file"));
                    }
                    got += n;
                }
                _done += got;
                return got;
            }

        private:
            tracked_ptr<detail::CfbData> _s;
            detail::CfbStream _st;
            uint64_t _done = 0;
            uint32_t _next;
            uint32_t _within = 0;
        };
    }

    namespace detail {
        struct CompoundFileAccess {
            static expected<compound_file, error> make(const tracked_ptr<compound_file::State>& s) {
                Parser p(*s);
                if (auto r = p.run(); !r) {
                    return unexpected<error>(r.error());
                }
                compound_file f;
                f._s = s;
                return f;
            }
        };
    }

    expected<compound_file, error> compound_file::_read(const slice<const byte>& file, const limits& l) noexcept {
        tracked_ptr<State> s = make_tracked<State>();
        s->memory = file;
        s->file_size = file.size();
        s->lim = l;
        return detail::CompoundFileAccess::make(s);
    }

    expected<compound_file, error> compound_file::read(span<const byte> file, const limits& l) noexcept {
        tracked_ptr<State> s = make_tracked<State>();
        s->owned = vector<byte>(file.begin(), file.end());   // a span has no owner: copied once, kept by the state
        s->memory = s->owned.as_slice();
        s->file_size = s->owned.size();
        s->lim = l;
        return detail::CompoundFileAccess::make(s);
    }

    expected<compound_file, error> compound_file::open(const io::file& file, const limits& l) {
        auto info = file.stat();
        if (!info) {
            return unexpected<error>(error(info.error(), 0));
        }
        tracked_ptr<State> s = make_tracked<State>();
        s->file = file;
        s->file_size = info->size;
        s->lim = l;
        return detail::CompoundFileAccess::make(s);
    }

    expected<compound_file, error> compound_file::load(string_view path, const limits& l) {
        auto data = io::read_file(path);
        if (!data) {
            return unexpected<error>(error(data.error(), 0));
        }
        tracked_ptr<State> s = make_tracked<State>();
        s->owned = std::move(*data);
        s->memory = s->owned.as_slice();
        s->file_size = s->owned.size();
        s->lim = l;
        return detail::CompoundFileAccess::make(s);
    }

    slice<const compound_file::entry> compound_file::entries() const noexcept {
        if (!_s) {
            return {};
        }
        return _s->entries;   // the buffer's: the entries live as long as the slice
    }

    namespace {
        // The index of the entry of a path, or SIZE_MAX
        size_t index_of(const detail::CfbData& s, std::string_view path) noexcept {
            bool bad = false;
            size_t lo = 0, hi = s.entries.size();
            while (lo < hi) {
                size_t mid = lo + (hi - lo) / 2;
                int c = detail::cfb_compare(s.entries[mid].path.as_string_view(), path, bad);
                if (bad) {
                    return SIZE_MAX;
                }
                if (c == 0) {
                    return mid;
                }
                if (c < 0) {
                    lo = mid + 1;
                } else {
                    hi = mid;
                }
            }
            return SIZE_MAX;
        }
    }

    optional<compound_file::entry> compound_file::find(string_view path) const {
        if (!_s) {
            return nullopt;
        }
        size_t i = index_of(*_s, path);
        if (i == SIZE_MAX) {
            return nullopt;
        }
        return _s->entries[i];
    }

    expected<io::reader, error> compound_file::open_stream(string_view path) const {
        size_t i = _s ? index_of(*_s, path) : SIZE_MAX;
        if (i == SIZE_MAX || _s->streams[i].storage) {
            return unexpected<error>(error(errc::missing_field, 0, string("compound file: no stream \"" + std::string(path.substr(0, 96)) + "\"")));
        }
        tracked_ptr<StreamReader> r = make_tracked<StreamReader>(static_pointer_cast<detail::CfbData>(_s), _s->streams[i]);
        return io::reader(r);
    }

    expected<vector<byte>, error> compound_file::stream(string_view path) const {
        size_t i = _s ? index_of(*_s, path) : SIZE_MAX;
        if (i == SIZE_MAX || _s->streams[i].storage) {
            return unexpected<error>(error(errc::missing_field, 0, string("compound file: no stream \"" + std::string(path.substr(0, 96)) + "\"")));
        }
        const auto& st = _s->streams[i];
        if (st.size > _s->lim.max_stream) {
            return unexpected<error>(error(errc::limit_exceeded, 0, string("compound file: a stream past limits::max_stream")));
        }
        vector<byte> out(size_t(st.size));
        StreamReader r(static_pointer_cast<detail::CfbData>(_s), st);
        size_t done = 0;
        while (done < out.size()) {
            auto n = r.read(span<byte>(out.data() + done, out.size() - done));
            if (!n) {
                return unexpected<error>(error(n.error(), done));
            }
            if (*n == 0) {
                break;
            }
            done += *n;
        }
        return out;
    }
}
