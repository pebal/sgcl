//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/compress/detail/sevenzip_header.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/compress/detail/sevenzip_header.h>
#include <sgcl/compress/error.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/string.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace sgcl::inline v1::compress::detail {
    namespace sevenzip_format {
        bool Folder::encrypted() const noexcept {
            for (auto& c : coders) {
                if (c.method == Aes) {
                    return true;
                }
            }
            return false;
        }

        bool HeaderReader::bits(size_t n, std::vector<uint8_t>& out) noexcept {
            if ((n + 7) / 8 > left()) {
                return fail(errc::corrupt, "7z: the header ends early");
            }
            out.assign(n, 0);
            for (size_t i = 0; i < n; ++i) {
                out[i] = (_p[_at + i / 8] >> (7 - i % 8)) & 1;
            }
            _at += (n + 7) / 8;
            return true;
        }

        bool HeaderReader::digests(size_t n, std::vector<uint8_t>& has, std::vector<uint32_t>& crc) noexcept {
            if (!defined(n, has)) {
                return false;
            }
            crc.assign(n, 0);
            for (size_t i = 0; i < n; ++i) {
                if (has[i] && !u32(crc[i])) {
                    return false;
                }
            }
            return true;
        }

        bool HeaderReader::streams(Streams& s) noexcept {
            uint8_t id;
            if (!byte(id)) {
                return false;
            }
            if (id == kPackInfo) {
                if (!_pack_info(s) || !byte(id)) {
                    return false;
                }
            }
            if (id == kUnpackInfo) {
                if (!_unpack_info(s) || !byte(id)) {
                    return false;
                }
            }
            _default_substreams(s);
            if (id == kSubStreamsInfo) {
                if (!_substreams(s) || !byte(id)) {
                    return false;
                }
            }
            if (id != kEnd) {
                return fail(errc::corrupt, "7z: an unexpected property in the streams");
            }
            return _assign_packs(s);
        }

        bool HeaderReader::files(const Streams& s, std::vector<File>& files) noexcept {
            uint64_t n;
            if (!number(n)) {
                return false;
            }
            if (n > _limits.max_entries) {
                return fail(errc::too_large, "7z: more entries than the limit allows");
            }
            if (n > left()) {
                return fail(errc::corrupt, "7z: a count past what the header holds");
            }
            files.assign(size_t(n), File());
            size_t empty = 0;
            for (;;) {
                uint64_t type, size;
                if (!number(type)) {
                    return false;
                }
                if (type == kEnd) {
                    break;
                }
                if (!number(size) || size > left()) {
                    return fail(errc::corrupt, "7z: a property past the header's end");
                }
                size_t end = _at + size_t(size);
                std::vector<uint8_t> v;
                switch (type) {
                    case kEmptyStream:
                        if (!bits(files.size(), v)) {
                            return false;
                        }
                        empty = 0;
                        for (size_t i = 0; i < files.size(); ++i) {
                            files[i].empty_stream = v[i];
                            empty += v[i];
                        }
                        break;
                    case kEmptyFile:
                    case kAnti: {
                        if (!bits(empty, v)) {
                            return false;
                        }
                        for (size_t i = 0, k = 0; i < files.size(); ++i) {
                            if (files[i].empty_stream) {
                                (type == kEmptyFile ? files[i].empty_file : files[i].anti) = v[k++];
                            }
                        }
                        break;
                    }
                    case kName:
                        if (!_names(files, end)) {
                            return false;
                        }
                        break;
                    case kCTime:
                    case kATime:
                    case kMTime:
                    case kWinAttributes: {
                        uint8_t external;
                        if (!defined(files.size(), v) || !byte(external)) {
                            return false;
                        }
                        if (external) {
                            return fail(errc::unsupported, "7z: file properties in another stream");
                        }
                        for (size_t i = 0; i < files.size(); ++i) {
                            if (!v[i]) {
                                continue;
                            }
                            File& f = files[i];
                            if (type == kWinAttributes) {
                                if (!u32(f.attributes)) {
                                    return false;
                                }
                                f.has_attributes = true;
                            } else {
                                int k = type == kCTime ? 0 : type == kATime ? 1 : 2;
                                if (!u64(f.time[k])) {
                                    return false;
                                }
                                f.has_time[k] = true;
                            }
                        }
                        break;
                    }
                    default:
                        break;   // kDummy, kStartPos, kComment and what comes later: skipped
                }
                if (_at > end) {
                    return fail(errc::corrupt, "7z: a property longer than its size");
                }
                _at = end;
            }
            // the files with a stream take the substreams in order
            size_t with = 0;
            for (auto& f : files) {
                with += !f.empty_stream;
            }
            if (with != s.sub_sizes.size()) {
                return fail(errc::corrupt, "7z: the files do not match the streams");
            }
            return true;
        }

        bool HeaderReader::_pack_info(Streams& s) noexcept {
            uint64_t n;
            if (!number(s.pack_pos) || !count(n, 1, MaxStreams * 4096)) {
                return false;
            }
            s.pack_sizes.assign(size_t(n), 0);
            for (;;) {
                uint8_t id;
                if (!byte(id)) {
                    return false;
                }
                if (id == kEnd) {
                    return true;
                }
                if (id == kSize) {
                    for (auto& v : s.pack_sizes) {
                        if (!number(v)) {
                            return false;
                        }
                    }
                } else if (id == kCRC) {
                    std::vector<uint8_t> has;
                    std::vector<uint32_t> crc;
                    if (!digests(s.pack_sizes.size(), has, crc)) {
                        return false;
                    }
                } else {
                    return fail(errc::corrupt, "7z: an unexpected property in the pack info");
                }
            }
        }

        bool HeaderReader::_folder(Folder& f) noexcept {
            uint64_t n;
            if (!count(n, 2, MaxCoders)) {
                return false;
            }
            if (n == 0) {
                return fail(errc::corrupt, "7z: a folder of no coder");
            }
            f.coders.resize(size_t(n));
            uint32_t inputs = 0;
            for (auto& c : f.coders) {
                uint8_t flags;
                if (!byte(flags)) {
                    return false;
                }
                size_t id_size = flags & 0x0F;
                if (flags & 0x80) {
                    return fail(errc::unsupported, "7z: alternative methods");
                }
                if (id_size > 8 || id_size > left()) {
                    return fail(errc::corrupt, "7z: a method ID past 8 bytes");
                }
                c.method = 0;
                for (size_t i = 0; i < id_size; ++i) {
                    c.method = (c.method << 8) | _p[_at++];
                }
                if (flags & 0x10) {
                    uint64_t ins, outs;
                    if (!number(ins) || !number(outs)) {
                        return false;
                    }
                    if (ins == 0 || ins > MaxStreams || outs != 1) {
                        return fail(errc::unsupported, "7z: a coder of that many streams");
                    }
                    c.inputs = uint32_t(ins);
                }
                c.first_input = inputs;
                inputs += c.inputs;
                if (inputs > MaxStreams) {
                    return fail(errc::unsupported, "7z: a folder of that many streams");
                }
                if (flags & 0x20) {
                    uint64_t size;
                    if (!number(size) || size > left() || size > 0xFFFF) {
                        return fail(errc::corrupt, "7z: coder properties past the header's end");
                    }
                    c.props.assign(_p + _at, _p + _at + size);
                    _at += size_t(size);
                }
            }
            f.inputs = inputs;
            size_t binds = f.coders.size() - 1;
            std::vector<uint8_t> in_bound(inputs, 0), out_bound(f.coders.size(), 0);
            for (size_t i = 0; i < binds; ++i) {
                uint64_t in, out;
                if (!number(in) || !number(out)) {
                    return false;
                }
                if (in >= inputs || out >= f.coders.size() || in_bound[size_t(in)] || out_bound[size_t(out)]) {
                    return fail(errc::corrupt, "7z: an invalid bind pair");
                }
                in_bound[size_t(in)] = out_bound[size_t(out)] = 1;
                f.binds.push_back({uint32_t(in), uint32_t(out)});
            }
            size_t packed = inputs - binds;
            if (inputs < binds + 1) {
                return fail(errc::corrupt, "7z: a folder with no packed stream");
            }
            if (packed == 1) {
                for (uint32_t i = 0; i < inputs; ++i) {
                    if (!in_bound[i]) {
                        f.packed.push_back(i);
                        break;
                    }
                }
            } else {
                for (size_t i = 0; i < packed; ++i) {
                    uint64_t in;
                    if (!number(in)) {
                        return false;
                    }
                    if (in >= inputs || in_bound[size_t(in)]) {
                        return fail(errc::corrupt, "7z: an invalid packed stream index");
                    }
                    in_bound[size_t(in)] = 1;
                    f.packed.push_back(uint32_t(in));
                }
            }
            if (f.packed.size() != packed) {
                return fail(errc::corrupt, "7z: an invalid packed stream index");
            }
            for (uint32_t i = 0; i < f.coders.size(); ++i) {
                if (!out_bound[i]) {
                    f.main = i;
                }
            }
            return true;
        }

        bool HeaderReader::_unpack_info(Streams& s) noexcept {
            uint64_t n;
            uint8_t external;
            // every folder takes a packed stream of its own at least, and
            // the pack info (at most 262 144 streams) comes before: the
            // folders' table is never larger than that, nor than the
            // entries the limit allows, before it is made (audit compress-b 2)
            if (!expect(kFolder) || !count(n, 3, s.pack_sizes.size()) || !byte(external)) {
                return false;
            }
            if (n > _limits.max_entries) {
                return fail(errc::too_large, "7z: more folders than the limit on entries allows");
            }
            if (external) {
                return fail(errc::unsupported, "7z: folders in another stream");
            }
            s.folders.resize(size_t(n));
            for (auto& f : s.folders) {
                if (!_folder(f)) {
                    return false;
                }
            }
            if (!expect(kCodersUnpackSize)) {
                return false;
            }
            for (auto& f : s.folders) {
                f.sizes.resize(f.coders.size());
                for (auto& v : f.sizes) {
                    if (!number(v)) {
                        return false;
                    }
                }
            }
            for (;;) {
                uint8_t id;
                if (!byte(id)) {
                    return false;
                }
                if (id == kEnd) {
                    return true;
                }
                if (id != kCRC) {
                    return fail(errc::corrupt, "7z: an unexpected property in the unpack info");
                }
                std::vector<uint8_t> has;
                std::vector<uint32_t> crc;
                if (!digests(s.folders.size(), has, crc)) {
                    return false;
                }
                for (size_t i = 0; i < s.folders.size(); ++i) {
                    s.folders[i].has_crc = has[i];
                    s.folders[i].crc = crc[i];
                }
            }
        }

        void HeaderReader::_default_substreams(Streams& s) noexcept {
            s.sub_sizes.clear();
            s.sub_has_crc.clear();
            s.sub_crc.clear();
            for (auto& f : s.folders) {
                f.substreams = 1;
                s.sub_sizes.push_back(f.size());
                s.sub_has_crc.push_back(f.has_crc);
                s.sub_crc.push_back(f.crc);
            }
        }

        bool HeaderReader::_substreams(Streams& s) noexcept {
            uint8_t id;
            if (!byte(id)) {
                return false;
            }
            uint64_t total = s.folders.size();
            if (id == kNumUnpackStream) {
                total = 0;
                for (auto& f : s.folders) {
                    if (!number(f.substreams)) {
                        return false;
                    }
                    total += f.substreams;
                    if (f.substreams > _limits.max_entries || total > _limits.max_entries) {
                        return fail(errc::too_large, "7z: more entries than the limit allows");
                    }
                }
                if (!byte(id)) {
                    return false;
                }
            }
            // the sizes: every one but the last of a folder given, the last
            // the rest. The table grows as they are read: a count of a few
            // bytes states up to max_entries substreams, while every size
            // but a folder's last takes a byte of the header at least, so
            // no more is set aside than the bytes left can hold, which is
            // all of it for a header that holds its sizes (the count alone
            // set 13 bytes a substream aside: 13 MB for a header of 33 bytes)
            uint64_t with = 0;
            for (auto& f : s.folders) {
                with += f.substreams != 0;
            }
            s.sub_sizes.clear();
            s.sub_sizes.reserve(size_t(std::min<uint64_t>(total, with + left())));
            for (auto& f : s.folders) {
                if (f.substreams == 0) {
                    continue;
                }
                uint64_t sum = 0;
                for (uint64_t i = 0; i + 1 < f.substreams; ++i) {
                    uint64_t v = 0;
                    if (id == kSize && !number(v)) {
                        return false;
                    }
                    if (id != kSize) {
                        return fail(errc::corrupt, "7z: substreams without their sizes");
                    }
                    if (v > f.size() - sum) {
                        return fail(errc::corrupt, "7z: substreams larger than their folder");
                    }
                    sum += v;
                    s.sub_sizes.push_back(v);
                }
                s.sub_sizes.push_back(f.size() - sum);
            }
            s.sub_has_crc.assign(s.sub_sizes.size(), 0);
            s.sub_crc.assign(s.sub_sizes.size(), 0);
            size_t k = 0;
            if (id == kSize && !byte(id)) {
                return false;
            }
            // the CRCs of the substreams whose folder's CRC does not stand for them
            size_t unknown = 0;
            for (auto& f : s.folders) {
                if (f.substreams != 1 || !f.has_crc) {
                    unknown += size_t(f.substreams);
                }
            }
            std::vector<uint8_t> has(unknown, 0);
            std::vector<uint32_t> crc(unknown, 0);
            for (;;) {
                if (id == kEnd) {
                    break;
                }
                if (id == kCRC) {
                    if (!digests(unknown, has, crc)) {
                        return false;
                    }
                } else {
                    return fail(errc::corrupt, "7z: an unexpected property in the substreams");
                }
                if (!byte(id)) {
                    return false;
                }
            }
            k = 0;
            size_t u = 0;
            for (auto& f : s.folders) {
                if (f.substreams == 1 && f.has_crc) {
                    s.sub_has_crc[k] = 1;
                    s.sub_crc[k] = f.crc;
                    ++k;
                    continue;
                }
                for (uint64_t i = 0; i < f.substreams; ++i, ++k, ++u) {
                    s.sub_has_crc[k] = has[u];
                    s.sub_crc[k] = crc[u];
                }
            }
            return true;
        }

        bool HeaderReader::_assign_packs(Streams& s) noexcept {
            size_t next = 0;
            for (auto& f : s.folders) {
                f.first_pack = next;
                next += f.packed.size();
            }
            if (next > s.pack_sizes.size()) {
                return fail(errc::corrupt, "7z: folders need more packed streams than there are");
            }
            uint64_t at = SignatureSize + s.pack_pos;
            if (at < s.pack_pos) {
                return fail(errc::corrupt, "7z: packed streams past the archive's end");
            }
            s.pack_offsets.resize(s.pack_sizes.size());
            for (size_t i = 0; i < s.pack_sizes.size(); ++i) {
                s.pack_offsets[i] = at;
                if (at + s.pack_sizes[i] < at) {
                    return fail(errc::corrupt, "7z: packed streams past the archive's end");
                }
                at += s.pack_sizes[i];
            }
            return true;
        }

        bool HeaderReader::_names(std::vector<File>& files, size_t end) noexcept {
            uint8_t external;
            if (!byte(external)) {
                return false;
            }
            if (external) {
                return fail(errc::unsupported, "7z: names in another stream");
            }
            for (auto& f : files) {
                for (;;) {
                    if (end - _at < 2 || _at + 2 > _n) {
                        return fail(errc::corrupt, "7z: a name past the property's end");
                    }
                    char16_t c = char16_t(_p[_at] | _p[_at + 1] << 8);
                    _at += 2;
                    if (c == 0) {
                        break;
                    }
                    f.name.push_back(c);
                }
            }
            return true;
        }

        optional<std::string> utf16_to_utf8(const std::u16string& s) noexcept {
            std::string out;
            out.reserve(s.size());
            for (size_t i = 0; i < s.size(); ++i) {
                uint32_t c = s[i];
                if (c >= 0xD800 && c < 0xDC00) {
                    if (i + 1 == s.size() || s[i + 1] < 0xDC00 || s[i + 1] >= 0xE000) {
                        return nullopt;
                    }
                    c = 0x10000 + ((c - 0xD800) << 10) + (s[++i] - 0xDC00);
                } else if (c >= 0xDC00 && c < 0xE000) {
                    return nullopt;
                }
                if (c < 0x80) {
                    out += char(c);
                } else if (c < 0x800) {
                    out += char(0xC0 | (c >> 6));
                    out += char(0x80 | (c & 0x3F));
                } else if (c < 0x10000) {
                    out += char(0xE0 | (c >> 12));
                    out += char(0x80 | ((c >> 6) & 0x3F));
                    out += char(0x80 | (c & 0x3F));
                } else {
                    out += char(0xF0 | (c >> 18));
                    out += char(0x80 | ((c >> 12) & 0x3F));
                    out += char(0x80 | ((c >> 6) & 0x3F));
                    out += char(0x80 | (c & 0x3F));
                }
            }
            return out;
        }
    }
}

namespace sgcl::inline v1::compress::detail {
    namespace sevenzip_format {
        bool HeaderReader::fail(errc code, const char* text) noexcept {
            if (!_error) {
                _error = error(code, _origin + _at, string(text));
            }
            return false;
        }

        bool HeaderReader::number(uint64_t& v) noexcept {
            uint8_t first;
            if (!byte(first)) {
                return false;
            }
            v = 0;
            uint8_t mask = 0x80;
            for (int i = 0; i < 8; ++i, mask >>= 1) {
                if (!(first & mask)) {
                    v |= uint64_t(first & (mask - 1)) << (8 * i);
                    return true;
                }
                uint8_t b;
                if (!byte(b)) {
                    return false;
                }
                v |= uint64_t(b) << (8 * i);
            }
            return true;
        }
    }
}
