//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/compress/detail/stream.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/async/coroutine.h>
#include <sgcl/compress/detail/block.h>
#include <sgcl/compress/detail/deflate.h>
#include <sgcl/compress/detail/stream.h>
#include <sgcl/compress/error.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/string.h>
#include <sgcl/io/error.h>
#include <sgcl/io/reader.h>

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <utility>

namespace sgcl::inline v1::compress::detail {
    // The task holds the room by the slice it is given; what the source
    // reports past the room is never counted (no byte of the room past it is read)
    expected<size_t, io::error> read_waited(const io::reader& in, const slice<byte>& room) {
        auto r = async::spawn(in.async_read(room)).wait();
        if (r && *r > room.size()) {
            return room.size();
        }
        return r;
    }

    LentOutput::LentOutput() noexcept {
        auto& k = _kept();
        for (auto& slot : k.slots) {
            if (!slot.lent) {
                slot.lent = true;
                _slot = &slot;
                _out.swap(slot.room);
                break;
            }
        }
        _out.clear();
    }

    auto LentOutput::_kept() noexcept -> Kept& {
        thread_local Kept kept;
        return kept;
    }

    LentDeflater::LentDeflater(int level, const uint8_t* dictionary, size_t dictionary_size, size_t input_size) noexcept {
        auto& k = _kept();
        if (k.lent) {
            _own = std::make_unique<Deflater>(level, dictionary, dictionary_size);
            _deflater = _own.get();
            return;
        }
        if (k.deflater) {
            k.deflater->reset(level, dictionary, dictionary_size, input_size);
        } else {
            k.deflater = std::make_unique<Deflater>(level, dictionary, dictionary_size);
        }
        k.lent = true;
        _kept_by = &k;
        _deflater = k.deflater.get();
    }

    auto LentDeflater::_kept() noexcept -> Kept& {
        thread_local Kept kept;
        return kept;
    }

    namespace {
        struct KeptStreamDeflater : AfterRegistration {   // block.h: destroyed before the thread's registration
            std::unique_ptr<Deflater> deflater;
            int level = 0;
        };

        KeptStreamDeflater& kept_stream_deflater() noexcept {
            thread_local KeptStreamDeflater kept;
            return kept;
        }
    }

    std::unique_ptr<Deflater> take_stream_deflater(int level, const uint8_t* dictionary, size_t dictionary_size) {
        auto& k = kept_stream_deflater();
        if (k.deflater && k.level == level) {
            std::unique_ptr<Deflater> d = std::move(k.deflater);
            d->reset(dictionary, dictionary_size);
            return d;
        }
        return std::make_unique<Deflater>(level, dictionary, dictionary_size);
    }

    // One encoder kept per thread, of the level last closed: one of another
    // level takes the place (before, the first one kept stayed for good, so
    // a thread whose first stream was of level 0 made every later stream's
    // encoder anew: 424 960 B a gzip -6 stream instead of 2 560)
    void give_stream_deflater(std::unique_ptr<Deflater> d, int level) noexcept {
        auto& k = kept_stream_deflater();
        if (d && (!k.deflater || k.level != level)) {
            k.deflater = std::move(d);
            k.level = level;
        }
    }

    string latin1_to_utf8(const uint8_t* p, size_t n) noexcept {
        std::string s;
        s.reserve(n);
        for (size_t i = 0; i < n; ++i) {
            if (p[i] < 0x80) {
                s += char(p[i]);
            } else {
                s += char(0xC0 | (p[i] >> 6));
                s += char(0x80 | (p[i] & 0x3F));
            }
        }
        return string(s);
    }

    optional<std::string> utf8_to_latin1(const string& text) noexcept {
        std::string s;
        auto v = text.as_string_view();
        for (size_t i = 0; i < v.size(); ++i) {
            uint8_t c = uint8_t(v[i]);
            if (c < 0x80) {
                s += char(c);
            } else if ((c & 0xE0) == 0xC0 && c >= 0xC2 && i + 1 < v.size() && (uint8_t(v[i + 1]) & 0xC0) == 0x80) {
                uint32_t cp = (uint32_t(c & 0x1F) << 6) | (uint8_t(v[i + 1]) & 0x3F);
                if (cp > 0xFF) {
                    return nullopt;
                }
                s += char(cp);
                ++i;
            } else {
                return nullopt;
            }
        }
        return s;
    }
}

namespace sgcl::inline v1::compress::detail {
    auto ZlibFormat::header(const uint8_t* p, size_t n) noexcept -> Parsed {
        if (n < 2) {
            return Parsed::need();
        }
        uint8_t cmf = p[0], flg = p[1];
        if ((cmf & 15) != 8 || (cmf >> 4) > 7) {
            return Parsed::fail(errc::invalid_header, "zlib: not a deflate stream with a window of 32 KB or less");
        }
        if ((cmf * 256u + flg) % 31) {
            return Parsed::fail(errc::invalid_header, "zlib: header check bits do not match");
        }
        if (flg & 0x20) {
            if (n < 6) {
                return Parsed::need();
            }
            dictionary_id = be32(p + 2);
            return Parsed::done(6);
        }
        dictionary_id = nullopt;
        return Parsed::done(2);
    }
}
