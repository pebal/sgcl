//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/compress/detail/xz_format.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/compress/detail/bcj.h>
#include <sgcl/compress/detail/lzma2.h>
#include <sgcl/compress/detail/stream.h>
#include <sgcl/compress/detail/xz_format.h>
#include <sgcl/compress/error.h>
#include <sgcl/core/aliases.h>
#include <sgcl/hash/crc32.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>

namespace sgcl::inline v1::compress::detail {
    namespace xz_format {
        int read_vli(const uint8_t* p, size_t n, uint64_t& v) noexcept {
            v = 0;
            for (size_t i = 0; i < 9; ++i) {
                if (i == n) {
                    return 0;
                }
                uint8_t b = p[i];
                v |= uint64_t(b & 0x7F) << (7 * i);
                if (!(b & 0x80)) {
                    if (b == 0 && i > 0) {
                        return -1;
                    }
                    return int(i + 1);
                }
            }
            return -1;
        }

        void put_vli(std::vector<uint8_t>& out, uint64_t v) noexcept {
            while (v >= 0x80) {
                out.push_back(uint8_t(v | 0x80));
                v >>= 7;
            }
            out.push_back(uint8_t(v));
        }

        void Check::update(const uint8_t* p, size_t n) noexcept {
            if (!n) {
                return;
            }
            span<const byte> s(reinterpret_cast<const byte*>(p), n);
            switch (_type) {
                case 1: _crc32.update(s); break;
                case 4: _crc64.update(s); break;
                case 10: _sha256.update(s); break;
                default: break;
            }
        }

        void Check::value(uint8_t* out) const noexcept {
            switch (_type) {
                case 1: {
                    uint32_t v = _crc32.value();
                    for (int i = 0; i < 4; ++i) out[i] = uint8_t(v >> (8 * i));
                    break;
                }
                case 4: {
                    uint64_t v = _crc64.value();
                    for (int i = 0; i < 8; ++i) out[i] = uint8_t(v >> (8 * i));
                    break;
                }
                case 10: {
                    auto d = _sha256.value();
                    std::memcpy(out, d.data(), 32);
                    break;
                }
                default:
                    break;
            }
        }

        bool simple_kind(uint64_t id, SimpleKind& k) noexcept {
            switch (id) {
                case FilterDelta: k = SimpleKind::delta; return true;
                case 0x04: k = SimpleKind::x86; return true;
                case 0x05: k = SimpleKind::powerpc; return true;
                case 0x06: k = SimpleKind::ia64; return true;
                case 0x07: k = SimpleKind::arm; return true;
                case 0x08: k = SimpleKind::armt; return true;
                case 0x09: k = SimpleKind::sparc; return true;
                case 0x0A: k = SimpleKind::arm64; return true;
                case 0x0B: k = SimpleKind::riscv; return true;
                default: return false;
            }
        }

        Parsed parse_block_header(const uint8_t* p, size_t n, BlockHeader& h) noexcept {
            if (n < 1) {
                return Parsed::need();
            }
            size_t size = (size_t(p[0]) + 1) * 4;
            if (n < size) {
                return Parsed::need();
            }
            if (crc32(p, size - 4) != le32(p + size - 4)) {
                return Parsed::fail(errc::checksum, "xz: block header CRC-32 mismatch");
            }
            uint8_t flags = p[1];
            if (flags & 0x3C) {
                return Parsed::fail(errc::unsupported, "xz: reserved block flags set");
            }
            h = BlockHeader();
            h.size = size;
            h.count = size_t(flags & 3) + 1;
            size_t at = 2;
            const size_t stop = size - 4;
            auto vli = [&](uint64_t& v) noexcept {
                int k = read_vli(p + at, stop - at, v);
                if (k <= 0) {
                    return false;
                }
                at += size_t(k);
                return true;
            };
            if (flags & 0x40) {
                if (!vli(h.compressed) || h.compressed == 0) {
                    return Parsed::fail(errc::corrupt, "xz: invalid compressed size in a block header");
                }
            }
            if (flags & 0x80) {
                if (!vli(h.uncompressed)) {
                    return Parsed::fail(errc::corrupt, "xz: invalid uncompressed size in a block header");
                }
            }
            for (size_t i = 0; i < h.count; ++i) {
                uint64_t id, props;
                if (!vli(id) || !vli(props) || props > stop - at) {
                    return Parsed::fail(errc::corrupt, "xz: invalid filter flags in a block header");
                }
                const uint8_t* q = p + at;
                at += size_t(props);
                bool last = i + 1 == h.count;
                Filter& f = h.filters[i];
                f.id = id;
                SimpleKind kind;
                if (id == FilterLzma2) {
                    if (!last) {
                        return Parsed::fail(errc::unsupported, "xz: LZMA2 before the last filter");
                    }
                    if (props != 1 || !lzma2_dictionary(q[0], f.value)) {
                        return Parsed::fail(errc::corrupt, "xz: invalid LZMA2 properties");
                    }
                } else if (simple_kind(id, kind)) {
                    if (last) {
                        return Parsed::fail(errc::unsupported, "xz: a last filter other than LZMA2");
                    }
                    if (kind == SimpleKind::delta) {
                        if (props != 1) {
                            return Parsed::fail(errc::corrupt, "xz: invalid Delta properties");
                        }
                        f.value = uint32_t(q[0]) + 1;
                    } else if (props == 4) {
                        f.value = le32(q);
                        if (f.value % SimpleFilter::alignment(kind)) {
                            return Parsed::fail(errc::unsupported, "xz: a BCJ start offset out of alignment");
                        }
                    } else if (props != 0) {
                        return Parsed::fail(errc::corrupt, "xz: invalid BCJ properties");
                    }
                } else {
                    return Parsed::fail(errc::unsupported, "xz: unsupported filter");
                }
            }
            for (; at < stop; ++at) {
                if (p[at]) {
                    return Parsed::fail(errc::unsupported, "xz: block header padding not zero");
                }
            }
            return Parsed::done(size);
        }

        void decoding_chain(const BlockHeader& h, FilterChain& chain) noexcept {
            chain.clear();
            for (size_t i = h.count - 1; i-- > 0;) {
                SimpleKind kind;
                simple_kind(h.filters[i].id, kind);
                SimpleFilter f;
                if (kind == SimpleKind::delta) {
                    f.init(kind, false, 0, h.filters[i].value);
                } else {
                    f.init(kind, false, h.filters[i].value);
                }
                chain.add(f);
            }
        }

        void block_header(std::vector<uint8_t>& out, const Filter* filters, size_t count, uint64_t compressed, uint64_t uncompressed) noexcept {
            std::vector<uint8_t> h;
            h.push_back(0);
            uint8_t flags = uint8_t(count - 1);
            if (compressed != UINT64_MAX) flags |= 0x40;
            if (uncompressed != UINT64_MAX) flags |= 0x80;
            h.push_back(flags);
            if (compressed != UINT64_MAX) put_vli(h, compressed);
            if (uncompressed != UINT64_MAX) put_vli(h, uncompressed);
            for (size_t i = 0; i < count; ++i) {
                put_vli(h, filters[i].id);
                if (filters[i].id == FilterLzma2) {
                    put_vli(h, 1);
                    h.push_back(lzma2_dictionary_byte(filters[i].value));
                } else if (filters[i].id == FilterDelta) {
                    put_vli(h, 1);
                    h.push_back(uint8_t(filters[i].value - 1));
                } else {
                    put_vli(h, 0);
                }
            }
            while ((h.size() + 4) % 4) {
                h.push_back(0);
            }
            h[0] = uint8_t((h.size() + 4) / 4 - 1);
            put_le32(h, crc32(h.data(), h.size()));
            out.insert(out.end(), h.begin(), h.end());
        }

        void index_and_footer(std::vector<uint8_t>& out, const std::vector<Record>& records, uint8_t check) noexcept {
            std::vector<uint8_t> x;
            x.push_back(0);
            put_vli(x, records.size());
            for (auto& r : records) {
                put_vli(x, r.unpadded);
                put_vli(x, r.uncompressed);
            }
            while (x.size() % 4) {
                x.push_back(0);
            }
            put_le32(x, crc32(x.data(), x.size()));
            out.insert(out.end(), x.begin(), x.end());
            uint8_t tail[6];
            uint32_t backward = uint32_t(x.size() / 4 - 1);
            for (int i = 0; i < 4; ++i) tail[i] = uint8_t(backward >> (8 * i));
            tail[4] = 0;
            tail[5] = check;
            put_le32(out, crc32(tail, 6));
            out.insert(out.end(), tail, tail + 6);
            out.push_back('Y');
            out.push_back('Z');
        }

        Parsed parse_stream_header(const uint8_t* p, size_t n, uint8_t& check) noexcept {
            if (std::memcmp(p, Magic, std::min<size_t>(n, 6)) != 0) {
                return Parsed::fail(errc::invalid_header, "xz: not an xz stream");
            }
            if (n < StreamHeaderSize) {
                return Parsed::need();
            }
            if (crc32(p + 6, 2) != le32(p + 8)) {
                return Parsed::fail(errc::checksum, "xz: stream header CRC-32 mismatch");
            }
            if (p[6] != 0 || (p[7] & 0xF0)) {
                return Parsed::fail(errc::unsupported, "xz: reserved stream flags set");
            }
            check = p[7];
            if (!check_supported(check)) {
                return Parsed::fail(errc::unsupported, "xz: unsupported check type");
            }
            return Parsed::done(StreamHeaderSize);
        }

        Parsed parse_footer(const uint8_t* p, size_t n, uint64_t index_size, uint8_t check) noexcept {
            if (n < StreamHeaderSize) {
                return Parsed::need();
            }
            if (p[10] != 'Y' || p[11] != 'Z') {
                return Parsed::fail(errc::corrupt, "xz: stream footer magic missing");
            }
            if (crc32(p + 4, 6) != le32(p)) {
                return Parsed::fail(errc::checksum, "xz: stream footer CRC-32 mismatch");
            }
            if ((uint64_t(le32(p + 4)) + 1) * 4 != index_size) {
                return Parsed::fail(errc::corrupt, "xz: the footer's index size does not match the index");
            }
            if (p[8] != 0 || p[9] != check) {
                return Parsed::fail(errc::corrupt, "xz: the footer's flags differ from the header's");
            }
            return Parsed::done(StreamHeaderSize);
        }

        void IndexReader::start() noexcept {
            _phase = 0;
            _records = 0;
            _next = 0;
            _size = 1;   // the indicator, taken before
            _crc = hash::crc32();
            uint8_t zero = 0;
            _crc.update(span<const byte>(reinterpret_cast<const byte*>(&zero), 1));
        }

        auto IndexReader::step(const uint8_t* p, size_t n, span<const Record> blocks, size_t& used) noexcept -> Parsed {
            used = 0;
            auto take = [&](size_t k) noexcept {
                _crc.update(span<const byte>(reinterpret_cast<const byte*>(p + used), k));
                used += k;
                _size += k;
            };
            for (;;) {
                if (_phase == 0) {
                    uint64_t count;
                    int k = read_vli(p + used, n - used, count);
                    if (k == 0) {
                        return Parsed::need();
                    }
                    if (k < 0 || count != blocks.size()) {
                        return Parsed::fail(errc::corrupt, "xz: the index does not match the blocks");
                    }
                    take(size_t(k));
                    _records = count;
                    _phase = 1;
                } else if (_phase == 1) {
                    if (_next == _records) {
                        _phase = 2;
                        continue;
                    }
                    uint64_t unpadded, uncompressed;
                    int a = read_vli(p + used, n - used, unpadded);
                    if (a == 0) {
                        return Parsed::need();
                    }
                    int b = a < 0 ? -1 : read_vli(p + used + size_t(a), n - used - size_t(a), uncompressed);
                    if (b == 0) {
                        return Parsed::need();
                    }
                    if (a < 0 || b < 0 || unpadded != blocks[_next].unpadded || uncompressed != blocks[_next].uncompressed) {
                        return Parsed::fail(errc::corrupt, "xz: the index does not match the blocks");
                    }
                    take(size_t(a + b));
                    ++_next;
                } else if (_phase == 2) {
                    while (_size % 4) {
                        if (used == n) {
                            return Parsed::need();
                        }
                        if (p[used] != 0) {
                            return Parsed::fail(errc::corrupt, "xz: index padding not zero");
                        }
                        take(1);
                    }
                    _phase = 3;
                } else {
                    if (n - used < 4) {
                        return Parsed::need();
                    }
                    if (le32(p + used) != _crc.value()) {
                        return Parsed::fail(errc::checksum, "xz: index CRC-32 mismatch");
                    }
                    used += 4;
                    _size += 4;
                    return Parsed::done(used);
                }
            }
        }
    }
}

namespace sgcl::inline v1::compress::detail {
    namespace xz_format {
        size_t check_size(uint8_t type) noexcept {
            static constexpr uint8_t sizes[16] = {0, 4, 4, 4, 8, 8, 8, 16, 16, 16, 32, 32, 32, 64, 64, 64};
            return sizes[type & 15];
        }
    }
}
