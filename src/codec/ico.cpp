//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/codec/ico.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/codec/error.h>
#include <sgcl/codec/ico.h>
#include <sgcl/codec/image.h>
#include <sgcl/codec/options.h>
#include <sgcl/codec/png.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/vector.h>
#include <sgcl/io/reader.h>
#include <sgcl/io/writer.h>
#include <src/codec/detail/ico_codec.h>
#include <src/codec/detail/bmp_codec.h>
#include <src/codec/detail/input.h>
#include <src/codec/detail/output.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>

namespace sgcl::inline v1::codec {
    namespace detail {
        bool ico_directory(span<const byte> data, std::vector<IcoEntry>& entries, error& err) noexcept {
            const auto* p = reinterpret_cast<const uint8_t*>(data.data());
            const size_t n = data.size();
            auto le16 = [&](size_t at) { return uint32_t(p[at]) | uint32_t(p[at + 1]) << 8; };
            auto le32 = [&](size_t at) { return le16(at) | le16(at + 2) << 16; };
            if (n < 6) {
                err = ico_fail(errc::unexpected_end, n, "ico: the data ends in the header");
                return false;
            }
            if (le16(0) != 0 || (le16(2) != 1 && le16(2) != 2)) {
                err = ico_fail(errc::corrupt, 0, "ico: not an ICO or CUR header");
                return false;
            }
            const uint32_t count = le16(4);
            if (count == 0) {
                err = ico_fail(errc::corrupt, 4, "ico: a directory of no entry");
                return false;
            }
            if (n < 6 + size_t(count) * 16) {
                err = ico_fail(errc::unexpected_end, n, "ico: the data ends in the directory");
                return false;
            }
            entries.clear();
            for (uint32_t i = 0; i < count; ++i) {
                const size_t at = 6 + size_t(i) * 16;
                IcoEntry e;
                e.width = p[at] ? p[at] : 256;
                e.height = p[at + 1] ? p[at + 1] : 256;
                e.bits = le16(2) == 1 ? le16(at + 6) : 32;   // CUR: the hotspot there
                e.size = le32(at + 8);
                e.offset = le32(at + 12);
                if (uint64_t(e.offset) + e.size > n || e.size == 0) {
                    err = ico_fail(errc::corrupt, at + 8, "ico: an entry outside the data");
                    return false;
                }
                entries.push_back(e);
            }
            return true;
        }

        expected<image, error> ico_entry(span<const byte> data, const IcoEntry& e, const decode_options& o) noexcept {
            const span<const byte> body(data.data() + e.offset, e.size);
            const auto* p = reinterpret_cast<const uint8_t*>(body.data());
            if (e.size >= 8 && std::memcmp(p, "\x89PNG\r\n\x1a\n", 8) == 0) {
                return png::decode(body, o);
            }
            MemoryInput in(body);
            return BmpDecoder<MemoryInput>(in, o, true).run();
        }

        uint64_t ico_entry_pixels(span<const byte> data, const IcoEntry& e) noexcept {
            const auto* p = reinterpret_cast<const uint8_t*>(data.data()) + e.offset;
            auto le16 = [&](size_t at) { return uint32_t(p[at]) | uint32_t(p[at + 1]) << 8; };
            auto le32 = [&](size_t at) { return le16(at) | le16(at + 2) << 16; };
            auto be32 = [&](size_t at) { return uint32_t(p[at]) << 24 | uint32_t(p[at + 1]) << 16 | uint32_t(p[at + 2]) << 8 | p[at + 3]; };
            if (e.size >= 8 && std::memcmp(p, "\x89PNG\r\n\x1a\n", 8) == 0) {
                if (e.size < 24 || std::memcmp(p + 12, "IHDR", 4) != 0) {
                    return 0;
                }
                return uint64_t(be32(16)) * be32(20);
            }
            if (e.size < 12) {
                return 0;
            }
            const uint32_t hsize = le32(0);
            int64_t width, height;
            if (hsize == 12) {
                width = le16(4);
                height = int16_t(le16(6));
            } else if (hsize == 40 || hsize == 52 || hsize == 56 || hsize == 64 || hsize == 108 || hsize == 124) {
                width = int32_t(le32(4));
                height = int32_t(le32(8));
            } else {
                return 0;
            }
            height = (height < 0 ? -height : height) / 2;
            return width > 0 && height > 0 ? uint64_t(width) * uint64_t(height) : 0;
        }
    }

    auto ico::decode(span<const byte> data, const decode_options& o) noexcept -> expected<image, error> {
        std::vector<detail::IcoEntry> entries;
        error err;
        if (!detail::ico_directory(data, entries, err)) {
            return unexpected(err);
        }
        size_t best = 0;
        for (size_t i = 1; i < entries.size(); ++i) {
            const uint64_t a = uint64_t(entries[i].width) * entries[i].height, b = uint64_t(entries[best].width) * entries[best].height;
            if (a > b || (a == b && entries[i].bits > entries[best].bits)) {
                best = i;
            }
        }
        return detail::ico_entry(data, entries[best], o);
    }

    auto ico::decode(const io::reader& in, const decode_options& o) -> expected<image, error> {
        vector<byte> all;
        if (auto e = _read_all(in, o, all); !e) {
            return unexpected(e.error());
        }
        return decode(all.as_slice(), o);
    }

    auto ico::decode_all(span<const byte> data, const decode_options& o) noexcept -> expected<vector<image>, error> {
        std::vector<detail::IcoEntry> entries;
        error err;
        if (!detail::ico_directory(data, entries, err)) {
            return unexpected(err);
        }
        // entries of the same data (offset and size) are decoded once and
        // share the image (DESIGN 564 (7)): the first of each found by
        // sorting the directory, one pass over it (548 (c)); a repeat makes
        // no pixels and counts none against max_total_pixels
        std::vector<uint32_t> order(entries.size());
        for (uint32_t i = 0; i < order.size(); ++i) {
            order[i] = i;
        }
        std::sort(order.begin(), order.end(), [&](uint32_t a, uint32_t b) noexcept {
            const auto& x = entries[a];
            const auto& y = entries[b];
            return x.offset != y.offset ? x.offset < y.offset : x.size != y.size ? x.size < y.size : a < b;
        });
        std::vector<uint32_t> first(entries.size());
        for (size_t k = 0; k < order.size(); ++k) {
            const uint32_t i = order[k];
            const bool same = k && entries[order[k - 1]].offset == entries[i].offset && entries[order[k - 1]].size == entries[i].size;
            first[i] = same ? first[order[k - 1]] : i;
        }
        vector<image> out;
        uint64_t total = 0;   // the pixels of the entries so far (limits.max_total_pixels)
        for (uint32_t i = 0; i < entries.size(); ++i) {
            const auto& e = entries[i];
            if (first[i] != i) {
                const image shared = out[first[i]];   // a copy of the handle: the pixels shared
                out.push_back(shared);
                continue;
            }
            // counted before anything is allocated for the entry: too_large at its data past the limit
            if (auto t = detail::check_total(total, detail::ico_entry_pixels(data, e), o.limits, e.offset,
                                               "ico: entries of more pixels together than limits.max_total_pixels")) {
                return unexpected(*t);
            }
            auto im = detail::ico_entry(data, e, o);
            if (!im) {
                return unexpected(im.error());
            }
            out.push_back(*im);
        }
        return out;
    }

    auto ico::decode_all(const io::reader& in, const decode_options& o) -> expected<vector<image>, error> {
        vector<byte> all;
        if (auto e = _read_all(in, o, all); !e) {
            return unexpected(e.error());
        }
        return decode_all(all.as_slice(), o);
    }

    auto ico::encode(span<const image> images, const options& o) noexcept -> expected<vector<byte>, error> {
        vector<byte> out;
        detail::VectorSink sink{out, nullopt};
        if (!detail::ico_encode(images, o, sink)) {
            return unexpected(*sink.failure);
        }
        return out;
    }

    auto ico::encode(span<const image> images, const io::writer& out, const options& o) -> expected<void, error> {
        detail::WriterSink sink{out, 0, nullopt};
        if (!detail::ico_encode(images, o, sink)) {
            return unexpected(*sink.failure);
        }
        return {};
    }

    auto ico::_read_all(const io::reader& in, const decode_options& o, vector<byte>& all) -> expected<void, error> {
        detail::ReaderInput source(in);
        const uint64_t most = std::max<uint64_t>(detail::stream_limit(o.limits, 4, 65536), 1u << 20);
        for (;;) {
            const uint8_t* p;
            size_t got;
            if (!source.peek(65536, p, got)) {
                return unexpected(*source.failure);
            }
            if (got == 0) {
                return {};
            }
            if (all.size() + got > most) {
                return unexpected(error(errc::too_large, all.size()));
            }
            all.insert(all.end(), reinterpret_cast<const byte*>(p), reinterpret_cast<const byte*>(p) + got);
            source.consume(got);
        }
    }
}
