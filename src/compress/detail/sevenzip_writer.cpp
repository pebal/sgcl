//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/compress/detail/sevenzip_writer.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/compress/detail/bcj.h>
#include <sgcl/compress/detail/bzip2_encode.h>
#include <sgcl/compress/detail/deflate.h>
#include <sgcl/compress/detail/lzma2.h>
#include <sgcl/compress/detail/lzma_decoder.h>
#include <sgcl/compress/detail/lzma_encoder.h>
#include <sgcl/compress/detail/ppmd7.h>
#include <sgcl/compress/detail/sevenzip_aes.h>
#include <sgcl/compress/detail/sevenzip_header.h>
#include <sgcl/compress/detail/sevenzip_writer.h>
#include <sgcl/compress/detail/stream.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/crypto/secret.h>
#include <sgcl/hash/crc32.h>
#if SGCL_SIMULATION
#include <src/sim/hooks.h>
#endif
#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace sgcl::inline v1::compress::detail {
    namespace sevenzip_writing {
        FilterChoice detect(const uint8_t* h, size_t n) noexcept {
            FilterChoice none;
            auto pick = [](SimpleKind k) noexcept {
                FilterChoice f;
                f.on = true;
                f.kind = k;
                return f;
            };
            if (n >= 20 && h[0] == 0x7F && h[1] == 'E' && h[2] == 'L' && h[3] == 'F') {
                bool big = h[5] == 2;
                uint32_t machine = big ? (uint32_t(h[18]) << 8 | h[19]) : le16(h + 18);
                switch (machine) {
                    case 0x03: case 0x3E: return pick(SimpleKind::x86);
                    case 0x28: return pick(SimpleKind::arm);
                    case 0xB7: return pick(SimpleKind::arm64);
                    case 0xF3: return pick(SimpleKind::riscv);
                    case 0x14: case 0x15: return big ? pick(SimpleKind::powerpc) : none;
                    case 0x02: case 0x12: case 0x2B: return big ? pick(SimpleKind::sparc) : none;
                    case 0x32: return pick(SimpleKind::ia64);
                    default: return none;
                }
            }
            if (n >= 8 && (h[0] == 0xCE || h[0] == 0xCF) && h[1] == 0xFA && h[2] == 0xED && h[3] == 0xFE) {
                uint32_t cpu = le32(h + 4);
                switch (cpu) {
                    case 7: case 0x01000007: return pick(SimpleKind::x86);
                    case 12: return pick(SimpleKind::arm);
                    case 0x0100000C: return pick(SimpleKind::arm64);
                    default: return none;
                }
            }
            if (n >= 8 && h[0] == 0xFE && h[1] == 0xED && h[2] == 0xFA && (h[3] == 0xCE || h[3] == 0xCF)) {
                uint32_t cpu = uint32_t(h[4]) << 24 | uint32_t(h[5]) << 16 | uint32_t(h[6]) << 8 | h[7];
                return cpu == 18 || cpu == 0x01000012 ? pick(SimpleKind::powerpc) : none;
            }
            if (n >= 0x40 && h[0] == 'M' && h[1] == 'Z') {
                uint32_t off = le32(h + 0x3C);
                if (off <= n - 6 && std::memcmp(h + off, "PE\0\0", 4) == 0) {
                    switch (le16(h + off + 4)) {
                        case 0x14C: case 0x8664: return pick(SimpleKind::x86);
                        case 0xAA64: return pick(SimpleKind::arm64);
                        case 0x1C0: return pick(SimpleKind::arm);
                        case 0x1C2: case 0x1C4: return pick(SimpleKind::armt);
                        case 0x200: return pick(SimpleKind::ia64);
                        case 0x5032: case 0x5064: return pick(SimpleKind::riscv);
                        default: return none;
                    }
                }
                return none;
            }
            if (n >= 36 && std::memcmp(h, "RIFF", 4) == 0 && std::memcmp(h + 8, "WAVEfmt ", 8) == 0) {
                uint32_t format = le16(h + 20);
                uint32_t align = le16(h + 32);
                if ((format == 1 || format == 0xFFFE) && align >= 1 && align <= 256) {
                    FilterChoice f;
                    f.on = true;
                    f.kind = SimpleKind::delta;
                    f.distance = align;
                    return f;
                }
            }
            return none;
        }

        uint64_t filter_method(const FilterChoice& f) noexcept {
            switch (f.kind) {
                case SimpleKind::x86: return X86;
                case SimpleKind::powerpc: return PowerPC;
                case SimpleKind::ia64: return Ia64;
                case SimpleKind::arm: return Arm;
                case SimpleKind::armt: return ArmThumb;
                case SimpleKind::sparc: return Sparc;
                case SimpleKind::arm64: return Arm64;
                case SimpleKind::riscv: return Riscv;
                case SimpleKind::delta: return Delta;
            }
            return 0;
        }

        bool utf8_to_utf16(std::string_view s, std::u16string& out) noexcept {
            out.clear();
            for (size_t i = 0; i < s.size();) {
                uint8_t c = uint8_t(s[i]);
                uint32_t cp;
                size_t len;
                if (c < 0x80) {
                    cp = c;
                    len = 1;
                } else if ((c & 0xE0) == 0xC0 && c >= 0xC2) {
                    cp = c & 0x1F;
                    len = 2;
                } else if ((c & 0xF0) == 0xE0) {
                    cp = c & 0x0F;
                    len = 3;
                } else if ((c & 0xF8) == 0xF0 && c <= 0xF4) {
                    cp = c & 0x07;
                    len = 4;
                } else {
                    return false;
                }
                if (i + len > s.size()) {
                    return false;
                }
                for (size_t k = 1; k < len; ++k) {
                    uint8_t d = uint8_t(s[i + k]);
                    if ((d & 0xC0) != 0x80) {
                        return false;
                    }
                    cp = (cp << 6) | (d & 0x3F);
                }
                if ((len == 3 && (cp < 0x800 || (cp >= 0xD800 && cp < 0xE000))) || (len == 4 && (cp < 0x10000 || cp > 0x10FFFF))) {
                    return false;
                }
                if (cp >= 0x10000) {
                    cp -= 0x10000;
                    out.push_back(char16_t(0xD800 + (cp >> 10)));
                    out.push_back(char16_t(0xDC00 + (cp & 0x3FF)));
                } else {
                    out.push_back(char16_t(cp));
                }
                i += len;
            }
            return true;
        }

        uint32_t round_dictionary(uint64_t n, uint32_t cap) noexcept {
            for (uint32_t b = 12; b < 32; ++b) {
                uint64_t two = uint64_t(1) << b;
                if (two >= n) {
                    return uint32_t(std::min<uint64_t>(two, cap));
                }
                if (two / 2 * 3 >= n) {
                    return uint32_t(std::min<uint64_t>(two / 2 * 3, cap));
                }
            }
            return cap;
        }

        void FolderEncoder::start(const FilterChoice& f) noexcept {
            _filter = f;
            _chain.clear();
            if (_key) {
                sevenzip_aes::random_bytes(_iv, 16);
                _cbc = std::make_unique<sevenzip_aes::Cbc>(*_key, _iv);
                _held = 0;
                _coded = 0;
            }
            if (f.on) {
                SimpleFilter s;
                s.init(f.kind, true, 0, f.kind == SimpleKind::delta ? f.distance : 1);
                _chain.add(s);
            }
            switch (_method) {
                case Method::lzma2:
                    if (!_lzma2) {
                        _lzma2 = std::make_unique<Lzma2Encoder>(_settings);
                    } else {
                        _lzma2->restart();
                    }
                    break;
                case Method::lzma:
                    if (!_lzma) {
                        _lzma = std::make_unique<LzmaEncoder>(_settings);
                    } else {
                        _lzma->restart();
                    }
                    break;
                case Method::ppmd:
                    // the model waits for the folder's data (_ppmd_start)
                    _ppmd_ready = false;
                    _ppmd_gathered.clear();
                    break;
                case Method::deflate:
                    if (!_deflate) {
                        _deflate = std::make_unique<Deflater>(_level);
                    } else {
                        _deflate->reset();
                    }
                    break;
                case Method::bzip2:
                    // 7z's level 0..9 as bzip2's block of 100 KB x max(1, level)
                    if (!_bzip2) {
                        _bzip2 = std::make_unique<Bzip2Encoder>(std::max(1, std::min(_level, 9)));
                    } else {
                        _bzip2->reset();
                    }
                    break;
                case Method::copy:
                    break;
            }
            _unpacked = 0;
        }

        void FolderEncoder::write(const uint8_t* p, size_t n, std::vector<uint8_t>& out) noexcept {
            _unpacked += n;
            size_t base = _begin(out);
            if (_chain.empty()) {
                _code(p, n, out);
            } else {
                while (n) {
                    size_t k = std::min(n, _chain.room());
                    _chain.push(p, k);
                    p += k;
                    n -= k;
                    _chain.run(false);
                    size_t r = _chain.ready_size();
                    _code(_chain.ready(), r, out);
                    _chain.take(r);
                }
            }
            _seal(out, base, false);
        }

        void FolderEncoder::finish(std::vector<uint8_t>& out) noexcept {
            size_t base = _begin(out);
            if (!_chain.empty()) {
                _chain.run(true);
                size_t r = _chain.ready_size();
                _code(_chain.ready(), r, out);
                _chain.take(r);
            }
            switch (_method) {
                case Method::lzma2:
                    (void)_lzma2->run(true, out);
                    _lzma2->finish(out);
                    break;
                case Method::lzma:
                    (void)_lzma->run(true, out);
                    _lzma->finish(false, out);
                    break;
                case Method::ppmd:
                    if (!_ppmd_ready) {
                        _ppmd_start(_ppmd_reduced(), out);
                    }
                    _ppmd->finish(out);
                    break;
                case Method::deflate:
                    _deflate->finish(out);
                    break;
                case Method::bzip2:
                    _bzip2->finish(out);
                    break;
                case Method::copy:
                    break;
            }
            _seal(out, base, true);
            _cbc.reset();
        }

        auto FolderEncoder::coders() const noexcept -> std::vector<CoderRecord> {
            std::vector<CoderRecord> c;
            CoderRecord m;
            switch (_method) {
                case Method::lzma2: {
                    m.method = Lzma2;
                    uint32_t d = round_dictionary(_unpacked, std::max(_settings.props.dictionary, lzma_model::DictionaryMin));
                    m.props.push_back(lzma2_dictionary_byte(d));
                    break;
                }
                case Method::lzma: {
                    m.method = Lzma;
                    uint32_t d = round_dictionary(_unpacked, std::max(_settings.props.dictionary, lzma_model::DictionaryMin));
                    m.props.push_back(_settings.props.to_byte());
                    for (int i = 0; i < 4; ++i) {
                        m.props.push_back(uint8_t(d >> (8 * i)));
                    }
                    break;
                }
                case Method::ppmd:
                    m.method = Ppmd;
                    m.props.push_back(uint8_t(_order));
                    for (int i = 0; i < 4; ++i) {
                        m.props.push_back(uint8_t(_ppmd_memory >> (8 * i)));
                    }
                    break;
                case Method::deflate:
                    m.method = Deflate;
                    break;
                case Method::bzip2:
                    m.method = Bzip2;   // 04 02 02, no properties: the stream's header names its block
                    break;
                case Method::copy:
                    m.method = Copy;
                    break;
            }
            if (_key) {
                CoderRecord a;
                a.method = Aes;
                a.props = sevenzip_aes::props(sevenzip_aes::WriteRounds, _salt, _iv);
                c.push_back(std::move(a));
            }
            c.push_back(m);
            if (_filter.on) {
                CoderRecord f;
                f.method = filter_method(_filter);
                if (_filter.kind == SimpleKind::delta) {
                    f.props.push_back(uint8_t(_filter.distance - 1));
                }
                c.push_back(f);
            }
            return c;
        }

        void FolderEncoder::_seal(std::vector<uint8_t>& out, size_t base, bool last) noexcept {
            if (!_cbc) {
                return;
            }
            size_t n = out.size() - base;
            _coded += n - _carried;
            if (last && (n & 15)) {
                out.resize(out.size() + (16 - (n & 15)), 0);
                n = out.size() - base;
            }
            size_t whole = n & ~size_t(15);
            _cbc->encrypt(out.data() + base, whole);
            _held = n - whole;
            sgcl::detail::copy_bytes(_hold, out.data() + base + whole, _held);
            out.resize(base + whole);
        }

        void FolderEncoder::_code(const uint8_t* p, size_t n, std::vector<uint8_t>& out) noexcept {
            switch (_method) {
                case Method::lzma2:
                    while (n) {
                        size_t k = _lzma2->append(p, n);
                        p += k;
                        n -= k;
                        (void)_lzma2->run(false, out);
                    }
                    break;
                case Method::lzma:
                    while (n) {
                        size_t k = _lzma->append(p, n);
                        p += k;
                        n -= k;
                        (void)_lzma->run(false, out);
                    }
                    break;
                case Method::ppmd:
                    if (!_ppmd_ready) {
                        _ppmd_gathered.insert(_ppmd_gathered.end(), p, p + n);
                        if (_ppmd_gathered.size() <= _memory / PpmdReduce) {
                            break;   // gathered: a folder that ends within it gets a model of its size
                        }
                        _ppmd_start(_memory, out);
                        break;
                    }
                    _ppmd->encode(p, n, out);
                    break;
                case Method::deflate:
                    _deflate->write(p, n, out);
                    break;
                case Method::bzip2:
                    _bzip2->write(p, n, out);
                    break;
                case Method::copy:
                    out.insert(out.end(), p, p + n);
                    break;
            }
        }

        void FolderEncoder::_ppmd_start(uint32_t memory, std::vector<uint8_t>& out) noexcept {
            if (!_ppmd) {
                _ppmd = std::make_unique<Ppmd7Encoder>(_order, memory);
            } else {
                _ppmd->restart(memory);
            }
            _ppmd_memory = memory;
            _ppmd_ready = true;
            if (!_ppmd_gathered.empty()) {
                _ppmd->encode(_ppmd_gathered.data(), _ppmd_gathered.size(), out);
            }
            _ppmd_gathered = std::vector<uint8_t>();
        }

        void put_number(std::vector<uint8_t>& out, uint64_t v) noexcept {
            uint8_t first = 0;
            uint8_t mask = 0x80;
            int i = 0;
            for (; i < 8; ++i) {
                if (v < (uint64_t(1) << (7 * (i + 1)))) {
                    first |= uint8_t(v >> (8 * i));
                    break;
                }
                first |= mask;
                mask >>= 1;
            }
            out.push_back(first);
            for (int k = 0; k < i; ++k) {
                out.push_back(uint8_t(v >> (8 * k)));
            }
        }

        void put_bits(std::vector<uint8_t>& out, const std::vector<uint8_t>& bits) noexcept {
            uint8_t b = 0;
            size_t k = 0;
            for (auto v : bits) {
                b |= uint8_t((v ? 1 : 0) << (7 - k));
                if (++k == 8) {
                    out.push_back(b);
                    b = 0;
                    k = 0;
                }
            }
            if (k) {
                out.push_back(b);
            }
        }

        void put_coder(std::vector<uint8_t>& out, const CoderRecord& c) noexcept {
            uint8_t id[8];
            size_t n = 0;
            uint64_t m = c.method;
            do {
                id[n++] = uint8_t(m);
                m >>= 8;
            } while (m);
            out.push_back(uint8_t(n | (c.props.empty() ? 0 : 0x20)));
            for (size_t i = n; i-- > 0;) {
                out.push_back(id[i]);
            }
            if (!c.props.empty()) {
                put_number(out, c.props.size());
                out.insert(out.end(), c.props.begin(), c.props.end());
            }
        }

        void put_folder(std::vector<uint8_t>& out, const std::vector<CoderRecord>& coders) noexcept {
            put_number(out, coders.size());
            for (auto& c : coders) {
                put_coder(out, c);
            }
            for (size_t i = 1; i < coders.size(); ++i) {
                put_number(out, i);       // the input of coder i (one input each)
                put_number(out, i - 1);   // fed by coder i-1's output
            }
        }

        std::vector<uint8_t> header(const std::vector<FolderRecord>& folders, const std::vector<FileRecord>& files) noexcept {
            std::vector<uint8_t> h;
            h.push_back(kHeader);
            if (!folders.empty()) {
                h.push_back(kMainStreamsInfo);
                h.push_back(kPackInfo);
                put_number(h, 0);
                put_number(h, folders.size());
                h.push_back(kSize);
                for (auto& f : folders) {
                    put_number(h, f.packed);
                }
                h.push_back(kEnd);
                h.push_back(kUnpackInfo);
                h.push_back(kFolder);
                put_number(h, folders.size());
                h.push_back(0);
                for (auto& f : folders) {
                    put_folder(h, f.coders);
                }
                h.push_back(kCodersUnpackSize);
                for (auto& f : folders) {
                    if (f.coder_sizes.size() == f.coders.size()) {
                        for (auto v : f.coder_sizes) {
                            put_number(h, v);
                        }
                    } else {
                        for (size_t i = 0; i < f.coders.size(); ++i) {
                            put_number(h, f.unpacked);   // every coder keeps the length
                        }
                    }
                }
                h.push_back(kEnd);
                h.push_back(kSubStreamsInfo);
                bool counts = false;
                for (auto& f : folders) {
                    counts |= f.sizes.size() != 1;
                }
                if (counts) {
                    h.push_back(kNumUnpackStream);
                    for (auto& f : folders) {
                        put_number(h, f.sizes.size());
                    }
                }
                bool sizes = false;
                for (auto& f : folders) {
                    sizes |= f.sizes.size() > 1;
                }
                if (sizes) {
                    h.push_back(kSize);
                    for (auto& f : folders) {
                        for (size_t i = 0; i + 1 < f.sizes.size(); ++i) {
                            put_number(h, f.sizes[i]);
                        }
                    }
                }
                h.push_back(kCRC);
                h.push_back(1);   // all defined
                for (auto& f : folders) {
                    for (auto c : f.crcs) {
                        put_le32(h, c);
                    }
                }
                h.push_back(kEnd);
                h.push_back(kEnd);
            }
            if (!files.empty()) {
                h.push_back(kFilesInfo);
                put_number(h, files.size());
                std::vector<uint8_t> v;
                size_t empty = 0;
                for (auto& f : files) {
                    empty += !f.stream;
                }
                if (empty) {
                    std::vector<uint8_t> bits;
                    for (auto& f : files) {
                        bits.push_back(!f.stream);
                    }
                    v.clear();
                    put_bits(v, bits);
                    h.push_back(kEmptyStream);
                    put_number(h, v.size());
                    h.insert(h.end(), v.begin(), v.end());
                    bits.clear();
                    bool any_file = false;
                    for (auto& f : files) {
                        if (!f.stream) {
                            bits.push_back(!f.directory);
                            any_file |= !f.directory;
                        }
                    }
                    if (any_file) {
                        v.clear();
                        put_bits(v, bits);
                        h.push_back(kEmptyFile);
                        put_number(h, v.size());
                        h.insert(h.end(), v.begin(), v.end());
                    }
                }
                v.clear();
                v.push_back(0);   // not external
                for (auto& f : files) {
                    for (char16_t c : f.name) {
                        v.push_back(uint8_t(c));
                        v.push_back(uint8_t(c >> 8));
                    }
                    v.push_back(0);
                    v.push_back(0);
                }
                h.push_back(kName);
                put_number(h, v.size());
                h.insert(h.end(), v.begin(), v.end());
                static constexpr uint8_t ids[3] = {kCTime, kATime, kMTime};
                for (int k = 0; k < 3; ++k) {
                    std::vector<uint8_t> defined;
                    size_t count = 0;
                    for (auto& f : files) {
                        defined.push_back(f.has_time[k]);
                        count += f.has_time[k];
                    }
                    if (!count) {
                        continue;
                    }
                    v.clear();
                    if (count == files.size()) {
                        v.push_back(1);
                    } else {
                        v.push_back(0);
                        put_bits(v, defined);
                    }
                    v.push_back(0);   // not external
                    for (auto& f : files) {
                        if (f.has_time[k]) {
                            put_le32(v, uint32_t(f.time[k]));
                            put_le32(v, uint32_t(f.time[k] >> 32));
                        }
                    }
                    h.push_back(ids[k]);
                    put_number(h, v.size());
                    h.insert(h.end(), v.begin(), v.end());
                }
                v.clear();
                v.push_back(1);   // all defined
                v.push_back(0);   // not external
                for (auto& f : files) {
                    put_le32(v, f.attributes);
                }
                h.push_back(kWinAttributes);
                put_number(h, v.size());
                h.insert(h.end(), v.begin(), v.end());
                h.push_back(kEnd);
            }
            h.push_back(kEnd);
            return h;
        }

        void packed_header(const std::vector<uint8_t>& plain, uint64_t pack_pos, std::vector<uint8_t>& packed, std::vector<uint8_t>& encoded,
                                  const crypto::secret<32>* key, const uint8_t* salt) noexcept {
            auto s = LzmaEncoderSettings::of(5, false);
            s.props.dictionary = uint32_t(1) << 20;
            auto enc = std::make_unique<LzmaEncoder>(s);
            enc->attach(plain.data(), plain.size());
            (void)enc->run(true, packed);
            enc->finish(false, packed);
            CoderRecord c;
            c.method = Lzma;
            c.props.push_back(s.props.to_byte());
            for (int i = 0; i < 4; ++i) {
                c.props.push_back(uint8_t(enc->dictionary() >> (8 * i)));
            }
            std::vector<CoderRecord> coders;
            std::vector<uint64_t> sizes;
            if (key) {
                uint8_t iv[16];
                sevenzip_aes::random_bytes(iv, 16);
                CoderRecord a;
                a.method = Aes;
                a.props = sevenzip_aes::props(sevenzip_aes::WriteRounds, salt, iv);
                coders.push_back(std::move(a));
                sizes.push_back(packed.size());
                packed.resize((packed.size() + 15) & ~size_t(15), 0);
                sevenzip_aes::Cbc(*key, iv).encrypt(packed.data(), packed.size());
            }
            coders.push_back(std::move(c));
            sizes.push_back(plain.size());
            auto& e = encoded;
            e.push_back(kEncodedHeader);
            e.push_back(kPackInfo);
            put_number(e, pack_pos);
            put_number(e, 1);
            e.push_back(kSize);
            put_number(e, packed.size());
            e.push_back(kEnd);
            e.push_back(kUnpackInfo);
            e.push_back(kFolder);
            put_number(e, 1);
            e.push_back(0);
            put_folder(e, coders);
            e.push_back(kCodersUnpackSize);
            for (auto v : sizes) {
                put_number(e, v);
            }
            e.push_back(kCRC);
            e.push_back(1);
            put_le32(e, hash::crc32::of(span<const byte>(reinterpret_cast<const byte*>(plain.data()), plain.size())));
            e.push_back(kEnd);
            e.push_back(kEnd);
        }

        std::vector<uint8_t> signature(uint64_t offset, const std::vector<uint8_t>& header) noexcept {
            std::vector<uint8_t> s(Signature, Signature + 6);
            s.push_back(0);
            s.push_back(4);
            std::vector<uint8_t> start;
            put_le32(start, uint32_t(offset));
            put_le32(start, uint32_t(offset >> 32));
            put_le32(start, uint32_t(header.size()));
            put_le32(start, uint32_t(uint64_t(header.size()) >> 32));
            put_le32(start, header.empty() ? 0 : hash::crc32::of(span<const byte>(reinterpret_cast<const byte*>(header.data()), header.size())));
            put_le32(s, hash::crc32::of(span<const byte>(reinterpret_cast<const byte*>(start.data()), start.size())));
            s.insert(s.end(), start.begin(), start.end());
            return s;
        }
    }
}

namespace sgcl::inline v1::compress::detail {
    namespace sevenzip_writing {
        void ppmd_of_level(int level, uint32_t& order, uint32_t& memory) noexcept {
            static constexpr uint8_t orders[10] = {3, 4, 4, 5, 5, 6, 8, 16, 24, 32};
            order = orders[level];
            memory = level >= 9 ? uint32_t(192) << 20 : uint32_t(1) << (level + 19);
        }
    }
}

namespace sgcl::inline v1::compress::detail::sevenzip_writing {
    uint64_t filetime_now() noexcept {
#if SGCL_SIMULATION
        auto ns = sim::detail::wall_now_ns();   // the run's wall clock
#else
        auto ns = std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
#endif
        return filetime_of_unix_nano(ns);
    }
}
