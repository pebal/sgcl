//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// A compound file written ([MS-CFB] v20240423), version 3: the header, the
// FAT, the DIFAT past 109 FAT sectors (2.5), the directory, the mini FAT, the
// mini stream (the streams under 4096 bytes, 2.4), then the larger streams,
// each in sectors that follow each other. Every byte not written by a
// structure is zero (2.7, 4.3); CLSIDs, state bits and times zero (2.6.1);
// each storage's children a balanced binary tree in the order of 2.6.4,
// every node black (2.6.4: the simplest valid tree)
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>
#include <sgcl/encoding/compound_file.h>
#include <sgcl/encoding/error.h>
#include <sgcl/io/error.h>
#include <sgcl/io/writer.h>
#include <src/core/detail/counted_memory.h>
#include <src/encoding/compound_file_state.h>
#include <sgcl/core/detail/bytes.h>

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <map>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace sgcl::inline v1::encoding {
    namespace {
        using detail::CfbDifSect;
        using detail::CfbEndOfChain;
        using detail::CfbFatSect;
        using detail::CfbFree;
        using detail::CfbMaxNameUnits;
        using detail::CfbMiniCutoff;
        using detail::CfbMiniSector;
        using detail::CfbNoStream;

        constexpr uint32_t SectorSize = 512;
        constexpr uint32_t PerSector = SectorSize / 4;   // FAT entries a sector

        error refuse(errc c, const std::string& words) {
            return error(c, 0, string("compound file writer: " + words));
        }

        SGCL_INLINE_HOT void put16(byte* p, uint32_t v) noexcept {
            p[0] = byte(v);
            p[1] = byte(v >> 8);
        }

        SGCL_INLINE_HOT void put32(byte* p, uint32_t v) noexcept {
            p[0] = byte(v);
            p[1] = byte(v >> 8);
            p[2] = byte(v >> 16);
            p[3] = byte(v >> 24);
        }

        SGCL_INLINE_HOT void put64(byte* p, uint64_t v) noexcept {
            put32(p, uint32_t(v));
            put32(p + 4, uint32_t(v >> 32));
        }

        // Whether a name is one the format takes: UTF-8, 1 to 31 UTF-16
        // units, none of NUL / \ : ! (2.6.1); its units into out
        const char* name_problem(std::string_view name, char16_t* out, size_t& units) noexcept {
            if (name.empty()) {
                return "an empty name";
            }
            units = detail::cfb_units(name, out, CfbMaxNameUnits + 1);
            if (units == SIZE_MAX) {
                return "a name that is not UTF-8";
            }
            if (units > CfbMaxNameUnits) {
                return "a name past 31 UTF-16 units";
            }
            for (char c : name) {
                if (c == 0 || c == '\\' || c == ':' || c == '!') {
                    return "a name with NUL, '\\', ':' or '!'";
                }
            }
            return nullptr;
        }
    }

    compound_file_writer::compound_file_writer()
    : _s(make_tracked<State>()) {   // the state made where H3 reads it: no writer holds a null word
        State::Node root;
        root.storage = true;
        _s->nodes.push_back(std::move(root));
    }

    namespace {
        // The node of a path, made (with its storages) when it is not there:
        // its index, or an error; checked whole before anything is made
        expected<uint32_t, error> add_node(detail::CfbWriterData& s, std::string_view path, bool storage, vector<byte>* data) {
            if (path.empty()) {
                return unexpected<error>(refuse(errc::invalid_value, "an empty path"));
            }
            auto& index = s.index;
            auto quoted = [&]() {
                return ": \"" + std::string(path.substr(0, 96)) + "\"";
            };
            // the names, and what is there already
            for (size_t from = 0;;) {
                size_t slash = path.find('/', from);
                bool last = slash == std::string_view::npos;
                std::string_view name = path.substr(from, last ? std::string_view::npos : slash - from);
                char16_t units[CfbMaxNameUnits + 2];
                size_t n = 0;
                if (const char* why = name_problem(name, units, n)) {
                    return unexpected<error>(refuse(errc::invalid_value, why + quoted()));
                }
                auto it = index.find(path.substr(0, last ? path.size() : slash));
                if (last) {
                    if (it != index.end()) {
                        return unexpected<error>(refuse(errc::invalid_value, "a name given twice in a storage" + quoted()));
                    }
                    break;
                }
                if (it != index.end() && !s.nodes[it->second].storage) {
                    return unexpected<error>(refuse(errc::invalid_value, "a stream used as a storage" + quoted()));
                }
                from = slash + 1;
            }
            // the storages made as needed, then the node
            uint32_t parent = 0;
            for (size_t from = 0;;) {
                size_t slash = path.find('/', from);
                bool last = slash == std::string_view::npos;
                const std::string_view prefix = path.substr(0, last ? path.size() : slash);
                auto it = index.find(prefix);
                if (it != index.end()) {
                    parent = it->second;
                } else {
                    detail::CfbWriterData::Node node;
                    node.path = string(prefix);
                    node.parent = parent;
                    node.storage = last ? storage : true;
                    if (last && data) {
                        node.data = std::move(*data);
                    }
                    s.nodes.push_back(std::move(node));
                    parent = uint32_t(s.nodes.size() - 1);
                    index.emplace(sgcl::detail::CountedString(prefix), parent);
                }
                if (last) {
                    return parent;
                }
                from = slash + 1;
            }
        }
    }

    expected<void, error> compound_file_writer::add_storage(string_view path) {
        auto r = add_node(*_s, path, true, nullptr);
        if (!r) {
            return unexpected<error>(r.error());
        }
        return {};
    }

    expected<void, error> compound_file_writer::add_stream(string_view path, vector<byte>&& data) {
        auto r = add_node(*_s, path, false, &data);
        if (!r) {
            return unexpected<error>(r.error());
        }
        return {};
    }

    namespace {
        // Where everything goes: the layout of 2.2-2.6 for the nodes
        struct Layout {
            uint32_t fat = 0, difat = 0, dir = 0, mini_fat = 0, mini_stream = 0;
            uint32_t total = 0;                      // sectors after the header
            uint32_t fat_at = 0, difat_at = 0, dir_at = 0, mini_fat_at = 0, mini_stream_at = 0, large_at = 0;
            uint64_t mini_size = 0;
            std::vector<uint32_t> start;             // each node's first (mini) sector
            std::vector<uint32_t> left, right, child;
        };

        SGCL_INLINE_HOT uint64_t ceil_div(uint64_t a, uint64_t b) noexcept {
            return (a + b - 1) / b;
        }

        expected<Layout, error> lay_out(const detail::CfbWriterData& s) {
            Layout l;
            size_t n = s.nodes.size();
            l.start.assign(n, CfbEndOfChain);
            l.left.assign(n, CfbNoStream);
            l.right.assign(n, CfbNoStream);
            l.child.assign(n, CfbNoStream);
            uint64_t minis = 0, large = 0;
            for (size_t i = 1; i < n; ++i) {
                const auto& node = s.nodes[i];
                if (node.storage) {
                    l.start[i] = 0;
                    continue;
                }
                uint64_t size = node.data.size();
                if (size == 0) {
                    continue;
                }
                if (size < CfbMiniCutoff) {
                    minis += ceil_div(size, CfbMiniSector);
                } else {
                    large += ceil_div(size, SectorSize);
                }
            }
            l.mini_size = minis * CfbMiniSector;
            uint64_t dir = ceil_div(n, SectorSize / 128);
            uint64_t mini_fat = ceil_div(minis, PerSector);
            uint64_t mini_stream = ceil_div(l.mini_size, SectorSize);
            uint64_t base = dir + mini_fat + mini_stream + large;
            // 2.9: a file of 512-byte sectors stays below 2 GB
            constexpr uint64_t MaxSectors = (uint64_t(1) << 31) / SectorSize - 1;
            if (base >= MaxSectors) {
                return unexpected<error>(refuse(errc::limit_exceeded, "a file of 2 GB or more (version 3)"));
            }
            uint64_t fat = 1, difat = 0;
            for (;;) {
                uint64_t total = base + fat + difat;
                uint64_t f = ceil_div(total, PerSector);
                uint64_t d = f > 109 ? ceil_div(f - 109, PerSector - 1) : 0;
                if (f == fat && d == difat) {
                    break;
                }
                fat = std::max(fat, f);
                difat = std::max(difat, d);
            }
            uint64_t total = base + fat + difat;
            if (total >= MaxSectors) {
                return unexpected<error>(refuse(errc::limit_exceeded, "a file of 2 GB or more (version 3)"));
            }
            l.fat = uint32_t(fat);
            l.difat = uint32_t(difat);
            l.dir = uint32_t(dir);
            l.mini_fat = uint32_t(mini_fat);
            l.mini_stream = uint32_t(mini_stream);
            l.total = uint32_t(total);
            l.fat_at = 0;
            l.difat_at = l.fat_at + l.fat;
            l.dir_at = l.difat_at + l.difat;
            l.mini_fat_at = l.dir_at + l.dir;
            l.mini_stream_at = l.mini_fat_at + l.mini_fat;
            l.large_at = l.mini_stream_at + l.mini_stream;
            // the streams' first sectors, in the order of the nodes
            uint32_t mini_next = 0, large_next = l.large_at;
            for (size_t i = 1; i < n; ++i) {
                const auto& node = s.nodes[i];
                uint64_t size = node.storage ? 0 : node.data.size();
                if (size == 0) {
                    continue;
                }
                if (size < CfbMiniCutoff) {
                    l.start[i] = mini_next;
                    mini_next += uint32_t(ceil_div(size, CfbMiniSector));
                } else {
                    l.start[i] = large_next;
                    large_next += uint32_t(ceil_div(size, SectorSize));
                }
            }
            // each storage's children: a balanced tree in the order of 2.6.4
            std::vector<std::vector<uint32_t>> children(n);
            for (uint32_t i = 1; i < n; ++i) {
                children[s.nodes[i].parent].push_back(i);
            }
            auto name_of = [&](uint32_t i) {
                std::string_view p = s.nodes[i].path.as_string_view();
                size_t slash = p.rfind('/');
                return slash == std::string_view::npos ? p : p.substr(slash + 1);
            };
            struct Range {
                uint32_t lo, hi;
                uint32_t parent;   // the node whose left or right it is; UINT32_MAX: the storage's child
                bool right;
            };
            std::vector<Range> stack;
            for (uint32_t st = 0; st < n; ++st) {
                auto& c = children[st];
                if (c.empty()) {
                    continue;
                }
                std::sort(c.begin(), c.end(), [&](uint32_t a, uint32_t b) {
                    bool bad = false;
                    return detail::cfb_compare(name_of(a), name_of(b), bad) < 0;
                });
                stack.push_back({0, uint32_t(c.size()), UINT32_MAX, false});
                while (!stack.empty()) {
                    Range r = stack.back();
                    stack.pop_back();
                    if (r.lo >= r.hi) {
                        continue;
                    }
                    uint32_t mid = r.lo + (r.hi - r.lo) / 2;
                    uint32_t node = c[mid];
                    if (r.parent == UINT32_MAX) {
                        l.child[st] = node;
                    } else if (r.right) {
                        l.right[r.parent] = node;
                    } else {
                        l.left[r.parent] = node;
                    }
                    stack.push_back({r.lo, mid, node, false});
                    stack.push_back({mid + 1, r.hi, node, true});
                }
            }
            return l;
        }

        // Where the bytes go: a buffer of the whole file, or a writer
        // through a buffer of 64 KB
        class Sink {
        public:
            explicit Sink(byte* memory) noexcept
            : _memory(memory) {
            }

            explicit Sink(const io::writer& out)
            : _out(&out), _buffer(size_t(64) << 10) {
            }

            bool put(const byte* p, size_t n) {
                if (_memory) {
                    sgcl::detail::copy_bytes(_memory + _at, p, n);
                    _at += n;
                    return true;
                }
                if (_used + n > _buffer.size()) {
                    if (!flush()) {
                        return false;
                    }
                    if (n >= _buffer.size()) {
                        return _write(p, n);
                    }
                }
                sgcl::detail::copy_bytes(_buffer.data() + _used, p, n);
                _used += n;
                return true;
            }

            bool zeros(size_t n) {
                static const byte Zero[512] = {};
                while (n) {
                    size_t k = std::min<size_t>(n, sizeof Zero);
                    if (!put(Zero, k)) {
                        return false;
                    }
                    n -= k;
                }
                return true;
            }

            bool flush() {
                if (_memory || _used == 0) {
                    return true;
                }
                bool ok = _write(_buffer.data(), _used);
                _used = 0;
                return ok;
            }

            optional<io::error> failure;

        private:
            byte* _memory = nullptr;
            size_t _at = 0;
            const io::writer* _out = nullptr;
            std::vector<byte> _buffer;
            size_t _used = 0;

            bool _write(const byte* p, size_t n) {
                while (n) {
                    auto w = _out->write(span<const byte>(p, n));
                    if (!w) {
                        failure = w.error();
                        return false;
                    }
                    if (*w == 0) {
                        failure = io::error(std::make_error_code(std::errc::io_error), "write", "compound file writer: a writer took nothing");
                        return false;
                    }
                    p += *w;
                    n -= *w;
                }
                return true;
            }
        };

        // The file into the sink, by the layout
        bool emit(const detail::CfbWriterData& s, const Layout& l, Sink& out) {
            size_t n = s.nodes.size();
            std::vector<byte> sector(SectorSize);
            auto sector_out = [&]() {
                return out.put(sector.data(), SectorSize);
            };
            // the header (2.2)
            {
                std::fill(sector.begin(), sector.end(), byte(0));
                static const uint8_t Magic[8] = {0xD0, 0xCF, 0x11, 0xE0, 0xA1, 0xB1, 0x1A, 0xE1};
                std::memcpy(sector.data(), Magic, 8);
                byte* h = sector.data();
                put16(h + 0x18, 0x003E);
                put16(h + 0x1A, 3);
                put16(h + 0x1C, 0xFFFE);
                put16(h + 0x1E, 9);
                put16(h + 0x20, 6);
                put32(h + 0x2C, l.fat);
                put32(h + 0x30, l.dir_at);
                put32(h + 0x38, CfbMiniCutoff);
                put32(h + 0x3C, l.mini_fat ? l.mini_fat_at : CfbEndOfChain);
                put32(h + 0x40, l.mini_fat);
                put32(h + 0x44, l.difat ? l.difat_at : CfbEndOfChain);
                put32(h + 0x48, l.difat);
                for (uint32_t i = 0; i < 109; ++i) {
                    put32(h + 0x4C + 4 * i, i < l.fat ? l.fat_at + i : CfbFree);
                }
                if (!sector_out()) {
                    return false;
                }
            }
            // the FAT (2.3): a sector at a time, its entries made as they go
            {
                uint32_t mini_stream_end = l.mini_stream_at + l.mini_stream;
                // the chains of the large streams: each one's sectors follow each other
                std::vector<std::pair<uint32_t, uint32_t>> runs;   // [first, last] of each large stream
                for (size_t i = 1; i < n; ++i) {
                    const auto& node = s.nodes[i];
                    uint64_t size = node.storage ? 0 : node.data.size();
                    if (size >= CfbMiniCutoff) {
                        runs.push_back({l.start[i], l.start[i] + uint32_t(ceil_div(size, SectorSize)) - 1});
                    }
                }
                size_t run = 0;
                uint32_t entry = 0;
                for (uint32_t f = 0; f < l.fat; ++f) {
                    for (uint32_t k = 0; k < PerSector; ++k, ++entry) {
                        uint32_t v = CfbFree;
                        if (entry < l.difat_at) {
                            v = CfbFatSect;
                        } else if (entry < l.dir_at) {
                            v = CfbDifSect;
                        } else if (entry < l.mini_fat_at) {
                            v = entry + 1 == l.mini_fat_at ? CfbEndOfChain : entry + 1;
                        } else if (entry < l.mini_stream_at) {
                            v = entry + 1 == l.mini_stream_at ? CfbEndOfChain : entry + 1;
                        } else if (entry < mini_stream_end) {
                            v = entry + 1 == mini_stream_end ? CfbEndOfChain : entry + 1;
                        } else if (entry < l.total) {
                            while (run < runs.size() && runs[run].second < entry) {
                                ++run;
                            }
                            v = entry == runs[run].second ? CfbEndOfChain : entry + 1;
                        }
                        put32(sector.data() + 4 * k, v);
                    }
                    if (!sector_out()) {
                        return false;
                    }
                }
            }
            // the DIFAT past the header's 109 (2.5)
            for (uint32_t d = 0; d < l.difat; ++d) {
                for (uint32_t k = 0; k < PerSector - 1; ++k) {
                    uint64_t i = 109 + uint64_t(d) * (PerSector - 1) + k;
                    put32(sector.data() + 4 * k, i < l.fat ? l.fat_at + uint32_t(i) : CfbFree);
                }
                put32(sector.data() + 4 * (PerSector - 1), d + 1 < l.difat ? l.difat_at + d + 1 : CfbEndOfChain);
                if (!sector_out()) {
                    return false;
                }
            }
            // the directory (2.6): four entries a sector, the rest free
            {
                uint32_t slots = l.dir * (SectorSize / 128);
                for (uint32_t i = 0; i < slots; ++i) {
                    byte* e = sector.data() + (i % 4) * 128;
                    std::memset(e, 0, 128);
                    put32(e + 0x44, CfbNoStream);
                    put32(e + 0x48, CfbNoStream);
                    put32(e + 0x4C, CfbNoStream);
                    if (i < n) {
                        std::string_view name;
                        if (i == 0) {
                            name = "Root Entry";
                        } else {
                            std::string_view p = s.nodes[i].path.as_string_view();
                            size_t slash = p.rfind('/');
                            name = slash == std::string_view::npos ? p : p.substr(slash + 1);
                        }
                        char16_t units[CfbMaxNameUnits + 2];
                        size_t count = detail::cfb_units(name, units, CfbMaxNameUnits + 1);
                        for (size_t k = 0; k < count; ++k) {
                            put16(e + 2 * k, units[k]);
                        }
                        put16(e + 0x40, uint32_t((count + 1) * 2));
                        e[0x42] = byte(i == 0 ? 5 : s.nodes[i].storage ? 1 : 2);
                        e[0x43] = byte(1);   // black
                        put32(e + 0x44, l.left[i]);
                        put32(e + 0x48, l.right[i]);
                        put32(e + 0x4C, s.nodes[i].storage ? l.child[i] : CfbNoStream);
                        if (i == 0) {
                            put32(e + 0x74, l.mini_size ? l.mini_stream_at : CfbEndOfChain);
                            put64(e + 0x78, l.mini_size);
                        } else if (!s.nodes[i].storage) {
                            put32(e + 0x74, l.start[i]);
                            put64(e + 0x78, s.nodes[i].data.size());
                        }
                    }
                    if (i % 4 == 3 && !sector_out()) {
                        return false;
                    }
                }
            }
            // the mini FAT (2.4): each small stream's mini sectors in a run
            {
                std::vector<uint32_t> ends;   // the last mini sector of each run
                for (size_t i = 1; i < n; ++i) {
                    uint64_t size = s.nodes[i].storage ? 0 : s.nodes[i].data.size();
                    if (size > 0 && size < CfbMiniCutoff) {
                        ends.push_back(l.start[i] + uint32_t(ceil_div(size, CfbMiniSector)) - 1);
                    }
                }
                uint32_t minis = uint32_t(l.mini_size / CfbMiniSector);
                size_t run = 0;
                uint32_t m = 0;
                for (uint32_t f = 0; f < l.mini_fat; ++f) {
                    for (uint32_t k = 0; k < PerSector; ++k, ++m) {
                        uint32_t v = CfbFree;
                        if (m < minis) {
                            while (run < ends.size() && ends[run] < m) {
                                ++run;
                            }
                            v = m == ends[run] ? CfbEndOfChain : m + 1;
                        }
                        put32(sector.data() + 4 * k, v);
                    }
                    if (!sector_out()) {
                        return false;
                    }
                }
            }
            // the mini stream: each small stream in 64-byte steps, zeros between
            {
                uint64_t written = 0;
                for (size_t i = 1; i < n; ++i) {
                    uint64_t size = s.nodes[i].storage ? 0 : s.nodes[i].data.size();
                    if (size > 0 && size < CfbMiniCutoff) {
                        if (!out.put(s.nodes[i].data.data(), size_t(size)) || !out.zeros(size_t(ceil_div(size, CfbMiniSector) * CfbMiniSector - size))) {
                            return false;
                        }
                        written += ceil_div(size, CfbMiniSector) * CfbMiniSector;
                    }
                }
                if (!out.zeros(size_t(uint64_t(l.mini_stream) * SectorSize - written))) {
                    return false;
                }
            }
            // the large streams
            for (size_t i = 1; i < n; ++i) {
                uint64_t size = s.nodes[i].storage ? 0 : s.nodes[i].data.size();
                if (size >= CfbMiniCutoff) {
                    if (!out.put(s.nodes[i].data.data(), size_t(size)) || !out.zeros(size_t(ceil_div(size, SectorSize) * SectorSize - size))) {
                        return false;
                    }
                }
            }
            return out.flush();
        }
    }

    expected<void, error> compound_file_writer::write(const io::writer& out) const {
        auto l = lay_out(*_s);
        if (!l) {
            return unexpected<error>(l.error());
        }
        Sink sink(out);
        if (!emit(*_s, *l, sink)) {
            return unexpected<error>(error(sink.failure ? *sink.failure : io::error(std::make_error_code(std::errc::io_error), "write", "compound file writer"), 0));
        }
        return {};
    }

    expected<vector<byte>, error> compound_file_writer::to_bytes() const {
        auto l = lay_out(*_s);
        if (!l) {
            return unexpected<error>(l.error());
        }
        vector<byte> bytes(size_t(uint64_t(l->total + 1) * SectorSize));
        Sink sink(bytes.data());
        emit(*_s, *l, sink);
        return bytes;
    }
}
