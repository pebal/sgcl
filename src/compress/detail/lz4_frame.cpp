//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/compress/detail/lz4_frame.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/compress/detail/block.h>
#include <sgcl/compress/detail/codec_stream.h>
#include <sgcl/compress/detail/lz4_block.h>
#include <sgcl/compress/detail/lz4_frame.h>
#include <sgcl/compress/detail/match_count.h>
#include <sgcl/compress/detail/stream.h>
#include <sgcl/compress/error.h>
#include <sgcl/compress/limits.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/detail/checked.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>
#include <sgcl/hash/detail/xxhash.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <utility>
#include <vector>

namespace sgcl::inline v1::compress::detail {
    void Lz4Engine::set_level(int level) noexcept {
        _level = level;
        if (level == 2 && !_mid) {
            _mid = std::make_unique<Lz4Mid>();
        }
        if (level >= 3 && !_hc) {
            _hc = std::make_unique<Lz4Hc>();
        }
    }

    uint32_t Lz4Engine::room(size_t n, size_t keep) noexcept {
        if (uint64_t(next) + n + Lz4Window >= Rebase) {
            // a multiple of the window: the chain's links sit at their
            // position modulo it, and stay where they are
            const uint32_t delta = (next > keep ? next - uint32_t(keep) : 0) & ~uint32_t(Lz4Window - 1);
            _fast.shift(delta);
            if (_mid) {
                _mid->shift(delta);
            }
            if (_hc) {
                _hc->shift(delta);
            }
            next -= delta;
        }
        return next;
    }

    void Lz4Engine::load(MatchOrigin o, const uint8_t* to) noexcept {
        if (_level < 2) {
            _fast.load(o, to);
        } else if (_level == 2) {
            _mid->load(o, to);
        } else {
            _hc->load(o, to);
        }
        const uint32_t end = o.of(to);
        if (end > next) {
            next = end;
        }
    }

    void Lz4Engine::copy_from(const Lz4Engine& o) noexcept {
        _level = o._level;
        next = o.next;
        if (_level < 2) {
            _fast = o._fast;
        } else if (_level == 2) {
            if (!_mid) {
                _mid = std::make_unique<Lz4Mid>();
            }
            _mid->copy_from(*o._mid);
        } else {
            if (!_hc) {
                _hc = std::make_unique<Lz4Hc>();
            }
            _hc->copy_from(*o._hc);
        }
    }

    void Lz4Engine::clear() noexcept {
        _fast.reset();
        if (_mid) {
            _mid->reset();
        }
        if (_hc) {
            _hc->reset();
        }
        next = 0;
    }

    LentLz4Engine::LentLz4Engine(int level) noexcept {
        auto& k = _kept();
        if (k.lent) {
            _own = std::make_unique<Lz4Engine>();
            _engine = _own.get();
        } else {
            if (!k.engine) {
                k.engine = std::make_unique<Lz4Engine>();
            }
            k.lent = true;
            _kept_by = &k;
            _engine = k.engine.get();
        }
        _engine->set_level(level);
    }

    uint8_t* LentLz4Engine::scratch(size_t n) noexcept {
        if (_kept_by && n <= KeepBytes) {
            auto& k = *_kept_by;
            if (k.scratch_size < n) {
                k.scratch.reset(new uint8_t[n]);
                k.scratch_size = n;
            }
            return k.scratch.get();
        }
        _own_scratch.reset(new uint8_t[n]);
        return _own_scratch.get();
    }

    auto LentLz4Engine::_kept() noexcept -> Kept& {
        thread_local Kept kept;
        return kept;
    }

    void Lz4FrameEncoder::reset() noexcept {
        if (_s.error) {
            return;
        }
        _fill = 0;
        _history = 0;
        _content.reset();
        const size_t d = _s.dictionary.size();
        if (d) {
            if (!_window) {
                _grow(0);
            }
            sgcl::detail::copy_bytes(_window.get() + Lz4Window - d, _s.dictionary.data(), d);
            _history = d;
            // the dictionary's positions in the tables, kept for the
            // independent blocks; the block always starts at the same index
            _engine.clear();
            _start = Lz4Window;
            const uint8_t* const block = _window.get() + Lz4Window;
            _engine.load({block - d, uint32_t(Lz4Window - d)}, block);
            if (!_s.linked) {
                _with_dictionary = std::make_unique<Lz4Engine>();
                _with_dictionary->copy_from(_engine);
            }
        }
    }

    void Lz4FrameEncoder::_grow(size_t need) noexcept {
        const size_t room = std::min(_block, std::max({need, _room * 2, size_t(16) << 10}));
        std::unique_ptr<uint8_t[]> w(new uint8_t[Lz4Window + room]);
        if (_window) {
            sgcl::detail::copy_bytes(w.get(), _window.get(), Lz4Window + _fill);
        }
        _window = std::move(w);
        _scratch.reset();
        _scratch.reset(new uint8_t[lz4_bound(room) + Lz4OutSlack]);
        _room = room;
    }

    vector<byte> lz4_compress_raw(const uint8_t* p, size_t n, int level, const std::vector<uint8_t>& dictionary) noexcept {
        if (n == 0) {
            // the block of no bytes, at every level and with any dictionary:
            // its one sequence, the last, of no literals and no match, a
            // token of 0 (LZ4 Block Format: the last sequence holds literals
            // only). The engine is not asked: an empty span may have no
            // buffer (a null pointer) for its origin to lie in
            const uint8_t token = 0;
            return to_vector(&token, 1);
        }
        LentLz4Engine engine(level);
        uint8_t* const out = engine.scratch(lz4_bound(n) + Lz4OutSlack);
        if (dictionary.empty()) {
            const uint32_t start = engine->room(n, 0);
            const uint8_t* end = engine->compress({p, start}, p, n, out);
            return to_vector(out, size_t(end - out));
        }
        // the dictionary right before the data, in one buffer
        const size_t d = dictionary.size();
        std::vector<uint8_t> joined(d + n);
        sgcl::detail::copy_bytes(joined.data(), dictionary.data(), d);
        sgcl::detail::copy_bytes(joined.data() + d, p, n);
        const uint32_t start = engine->room(d + n, 0);
        const MatchOrigin o{joined.data(), start};
        engine->load(o, joined.data() + d);
        const uint8_t* end = engine->compress(o, joined.data() + d, n, out);
        return to_vector(out, size_t(end - out));
    }

    const char* Lz4Descriptor::read(const uint8_t* p, size_t have, errc& code) noexcept {
        size = 0;
        if (have < 2) {
            return nullptr;
        }
        const uint8_t flg = p[0];
        const uint8_t bd = p[1];
        code = errc::invalid_header;
        if ((flg >> 6) != 1) {
            return "lz4: frame version not 01";
        }
        if (flg & 0x02 || bd & 0x8F) {
            return "lz4: reserved bits set in the frame descriptor";
        }
        block_id = (bd >> 4) & 7;
        if (block_id < 4) {
            return "lz4: a block size id below 4";
        }
        linked = !(flg & 0x20);
        block_checksum = flg & 0x10;
        has_size = flg & 0x08;
        content_checksum = flg & 0x04;
        has_dictionary = flg & 0x01;
        const size_t need = 2 + (has_size ? 8 : 0) + (has_dictionary ? 4 : 0) + 1;
        if (have < need) {
            return nullptr;
        }
        size_t k = 2;
        content_size = 0;
        if (has_size) {
            for (int i = 0; i < 8; ++i) {
                content_size |= uint64_t(p[k++]) << (8 * i);
            }
        }
        dictionary_id = 0;
        if (has_dictionary) {
            dictionary_id = lz4_le32(p + k);
            k += 4;
        }
        if (uint8_t(hash::detail::xxh32(p, k, 0) >> 8) != p[k]) {
            code = errc::checksum;
            return "lz4: the frame descriptor's checksum does not match";
        }
        size = need;
        return nullptr;
    }

    expected<vector<byte>, error> lz4_decompress_all(const uint8_t* p, size_t n, const limits& l) noexcept {
        auto fail = [](errc code, uint64_t at, const char* text) noexcept {
            return unexpected<error>(error(code, at, string(text)));
        };
        const uint64_t ceiling = l.max_size == UINT64_MAX ? UINT64_MAX : l.max_size + 1;
        vector<byte> result;
        size_t capacity = 0;
        size_t total = 0;
        auto out = [&]() noexcept {
            return reinterpret_cast<uint8_t*>(result.data());
        };
        // room up to `end` bytes (but one past the limit at most), and the
        // decoder's slack after it
        auto grow = [&](uint64_t end) noexcept {
            const uint64_t target = std::min(end, ceiling);
            if (target <= capacity) {
                return;
            }
            const uint64_t c = std::min<uint64_t>(std::max<uint64_t>({target, uint64_t(capacity) * 2, uint64_t(1) << 16}), ceiling);
            capacity = size_t(c);
            sgcl::detail::VectorOverwrite::resize(result, capacity + Lz4OutSlack);   // every byte written before it is returned: resize(total) below
        };
        // decodes a block of up to `block` bytes at total: false and the
        // failure set when it does not
        // (low_at: where the history starts in the result, SIZE_MAX for none)
        auto decode = [&](const uint8_t* data, size_t size, size_t block, size_t low_at, uint64_t at_block) noexcept
            -> optional<unexpected<error>> {
            // the most the block makes: 255 bytes per byte of it at most (a
            // match's length bytes), never past the frame's block size. The
            // room starts at 4 bytes a byte of it (or what the result holds
            // already) and grows where the decoder finds a sequence past it
            // (doubling, up to the most), the block going on from that
            // sequence, as the frame reader's: the header's block size and
            // the 255 are believed only as far as the bytes make them
            // (DESIGN 548 a, 564 (11): a block of 16 KiB set aside 4 MiB
            // whatever it made)
            const size_t most = size_t(std::min<uint64_t>(block, uint64_t(size) * 255 + 64));
            size_t room = size_t(std::min<uint64_t>(most, uint64_t(size) * 4 + 64));
            size_t made = 0, from = 0;
            for (;;) {
                grow(uint64_t(total) + room);
                uint8_t* dst = out() + total;
                const uint8_t* low = low_at == SIZE_MAX ? dst : out() + low_at;
                const size_t held = capacity - total;   // the room the result has, at least `room` below the limit
                const bool limited = held < room;
                const size_t end = std::min(held, most);
                auto r = lz4_decode_block(data + from, size - from, dst + made, dst + end, low);
                if (r.status == Lz4Decoded::ok) {
                    made += r.written;
                    break;
                }
                if (r.status == Lz4Decoded::overflow && limited) {
                    return fail(errc::too_large, at_block, "lz4: decompressed data past the limit");
                }
                if (r.status == Lz4Decoded::overflow && r.resume != SIZE_MAX && end < most && made + r.written + r.need <= most) {
                    made += r.written;
                    from += r.resume;
                    room = size_t(std::min<uint64_t>(most, std::max<uint64_t>(made + r.need, uint64_t(end) * 2)));
                    continue;
                }
                return fail(errc::corrupt, at_block + from + r.at, lz4_why(r.status));
            }
            total += made;
            if (total > l.max_size) {
                return fail(errc::too_large, at_block, "lz4: decompressed data past the limit");
            }
            return nullopt;
        };
        size_t at = 0;
        bool any = false;
        while (at < n || !any) {
            if (n - at < 4) {
                return fail(errc::unexpected_end, n, any ? "lz4: data after the last frame is not a frame" : "lz4: unexpected end before a frame");
            }
            const uint32_t magic = lz4_le32(p + at);
            any = true;
            if (lz4_skippable(magic)) {
                if (n - at < 8) {
                    return fail(errc::unexpected_end, n, "lz4: unexpected end in a skippable frame");
                }
                const uint64_t size = lz4_le32(p + at + 4);
                if (size > n - at - 8) {
                    return fail(errc::unexpected_end, n, "lz4: unexpected end in a skippable frame");
                }
                at += 8 + size_t(size);
                continue;
            }
            if (magic == Lz4LegacyMagic) {
                at += 4;
                while (at < n) {
                    if (n - at < 4) {
                        return fail(errc::unexpected_end, n, "lz4: unexpected end at a block's size");
                    }
                    const uint32_t v = lz4_le32(p + at);
                    if (v == Lz4Magic || v == Lz4LegacyMagic || lz4_skippable(v)) {
                        break;
                    }
                    if (v > lz4_bound(Lz4LegacyBlock)) {
                        return fail(errc::corrupt, at, "lz4: a legacy block larger than its bound");
                    }
                    if (v > n - at - 4) {
                        return fail(errc::unexpected_end, n, "lz4: unexpected end in a block");
                    }
                    if (auto e = decode(p + at + 4, v, Lz4LegacyBlock, SIZE_MAX, at + 4)) {
                        return *e;
                    }
                    at += 4 + v;
                }
                continue;
            }
            if (magic != Lz4Magic) {
                return fail(errc::invalid_header, at, at ? "lz4: data after the last frame is not a frame" : "lz4: not an LZ4 frame");
            }
            Lz4Descriptor d;
            errc code = errc::invalid_header;
            if (const char* wrong = d.read(p + at + 4, n - at - 4, code)) {
                return fail(code, at, wrong);
            }
            if (d.size == 0) {
                return fail(errc::unexpected_end, n, "lz4: unexpected end in a frame header");
            }
            if (d.has_dictionary) {
                return fail(errc::dictionary_required, at, "lz4: the frame was made with a dictionary");
            }
            const size_t block = lz4_block_bytes(d.block_id);
            if (block > l.max_memory) {
                return fail(errc::too_large, at, "lz4: the frame's block size needs more memory than the limit allows");
            }
            if (d.has_size) {
                if (d.content_size > l.max_size || total + d.content_size > l.max_size) {
                    return fail(errc::too_large, at, "lz4: decompressed data past the limit");
                }
                // the size the header gives, believed only as far as the
                // frame's bytes can make it (a byte of LZ4 makes 255 at
                // most): a header of 19 bytes saying 1 GiB sets aside no
                // gigabyte; doubling does the rest (audit compress-a 5)
                const sgcl::detail::IngressReserve reserve{.declared = d.content_size, .arrived = n - at, .ratio = 255};
                grow(total + reserve.initial());
            }
            at += 4 + d.size;
            const size_t frame_start = total;
            for (;;) {
                if (n - at < 4) {
                    return fail(errc::unexpected_end, n, "lz4: unexpected end at a block's size");
                }
                const uint32_t v = lz4_le32(p + at);
                at += 4;
                if (v == 0) {
                    break;
                }
                const bool stored = v & Lz4Stored;
                const size_t size = v & ~Lz4Stored;
                if (size > block) {
                    return fail(errc::corrupt, at - 4, "lz4: a block larger than the frame's block size");
                }
                const size_t want = size + (d.block_checksum ? 4 : 0);
                if (want > n - at) {
                    return fail(errc::unexpected_end, n, "lz4: unexpected end in a block");
                }
                const uint8_t* data = p + at;
                if (d.block_checksum && hash::detail::xxh32(data, size, 0) != lz4_le32(data + size)) {
                    return fail(errc::checksum, at, "lz4: a block's checksum does not match");
                }
                if (stored) {
                    grow(uint64_t(total) + size);
                    if (uint64_t(total) + size > l.max_size) {
                        return fail(errc::too_large, at, "lz4: decompressed data past the limit");
                    }
                    sgcl::detail::copy_bytes(out() + total, data, size);
                    total += size;
                } else if (auto e = decode(data, size, block, d.linked ? frame_start : SIZE_MAX, at)) {
                    return *e;
                }
                at += want;
            }
            if (d.content_checksum) {
                if (n - at < 4) {
                    return fail(errc::unexpected_end, n, "lz4: unexpected end at the content checksum");
                }
                if (lz4_le32(p + at) != hash::detail::xxh32(out() + frame_start, total - frame_start, 0)) {
                    return fail(errc::checksum, at, "lz4: the content checksum does not match");
                }
                at += 4;
            }
            if (d.has_size && total - frame_start != d.content_size) {
                return fail(errc::corrupt, at, "lz4: the content differs in size from the frame's header");
            }
        }
        result.resize(total);
        give_back_room(result, n);   // a room past twice the result and 8 times the input given back (DESIGN 1016)
        return result;
    }

    expected<vector<byte>, error> lz4_decompress_raw(const uint8_t* p, size_t n, size_t max_size, const std::vector<uint8_t>& dictionary) noexcept {
        auto failed = [](const Lz4DecodeResult& r) noexcept {
            if (r.status == Lz4Decoded::overflow) {
                return unexpected<error>(error(errc::too_large, r.at, string("lz4: the block decodes to more than the size given")));
            }
            return unexpected<error>(error(r.status == Lz4Decoded::truncated ? errc::unexpected_end : errc::corrupt, r.at, string(lz4_why(r.status))));
        };
        // no block makes more than 255 bytes a byte of it (a length byte of
        // 255), so the room needs no more than that, whatever the size given
        if (uint64_t(n) * 256 + 64 < max_size) {
            max_size = n * 256 + 64;
        }
        if (dictionary.empty()) {
            // straight into the result: the room of max_size, cut to what was made
            vector<byte> result;
            sgcl::detail::VectorOverwrite::resize(result, max_size + Lz4OutSlack);   // every byte up to written made by the decoder: resize below
            uint8_t* dst = reinterpret_cast<uint8_t*>(result.data());
            auto r = lz4_decode_block(p, n, dst, dst + max_size, dst);
            if (r.status != Lz4Decoded::ok) {
                return failed(r);
            }
            result.resize(r.written);
            give_back_room(result, n);   // the room of max_size or of 256 times the input given back past twice the result and 8 times the input (DESIGN 1016)
            return result;
        }
        const size_t d = dictionary.size();
        std::unique_ptr<uint8_t[]> room(new uint8_t[d + max_size + Lz4OutSlack]);
        sgcl::detail::copy_bytes(room.get(), dictionary.data(), d);
        auto r = lz4_decode_block(p, n, room.get() + d, room.get() + d + max_size, room.get());
        if (r.status != Lz4Decoded::ok) {
            return failed(r);
        }
        return to_vector(room.get() + d, r.written);
    }

    void Lz4FrameDecoder::reset() noexcept {
        _stage = Stage::magic;
        _have = 0;
        _frames = 0;
        _taken = 0;
        _out_begin = _out_end = 0;
        _history = 0;
        error = errc::corrupt;
        error_text = nullptr;
    }

    auto Lz4FrameDecoder::decode(const uint8_t*& in, const uint8_t* end, bool final, uint8_t* out, size_t& pos, size_t cap) noexcept -> CodecStatus {
        for (;;) {
            // what the last block made, handed out first
            if (_out_begin < _out_end) {
                const size_t k = std::min(_out_end - _out_begin, cap - pos);
                sgcl::detail::copy_bytes(out + pos, _window.get() + _out_begin, k);
                pos += k;
                _out_begin += k;
                if (_out_begin < _out_end) {
                    return CodecStatus::need_room;
                }
                _after_block();
            }
            switch (_stage) {
                case Stage::magic: {
                    if (!_gather(in, end, 4)) {
                        if (final) {
                            if (_have == 0 && _frames > 0) {
                                return CodecStatus::done;
                            }
                            return _fail(errc::unexpected_end, "lz4: unexpected end before a frame");
                        }
                        return CodecStatus::need_input;
                    }
                    const uint32_t magic = lz4_le32(_head);
                    _have = 0;
                    if (magic == Lz4Magic) {
                        _stage = Stage::descriptor;
                    } else if (lz4_skippable(magic)) {
                        _stage = Stage::skip_size;
                    } else if (magic == Lz4LegacyMagic) {
                        if (auto e = _make_window(Lz4LegacyBlock)) {
                            return *e;
                        }
                        _legacy = true;
                        _desc = Lz4Descriptor {};
                        _history = 0;
                        _stage = Stage::block_size;
                    } else {
                        return _fail(errc::invalid_header, _frames ? "lz4: data after the last frame is not a frame"
                                                                   : "lz4: not an LZ4 frame");
                    }
                    break;
                }
                case Stage::skip_size: {
                    if (!_gather(in, end, 4)) {
                        return _more(final, "lz4: unexpected end in a skippable frame");
                    }
                    _skip = lz4_le32(_head);
                    _have = 0;
                    _stage = Stage::skip;
                    break;
                }
                case Stage::skip: {
                    const size_t k = size_t(std::min<uint64_t>(_skip, uint64_t(end - in)));
                    in += k;
                    _taken += k;
                    _skip -= k;
                    if (_skip) {
                        return _more(final, "lz4: unexpected end in a skippable frame");
                    }
                    ++_frames;
                    _stage = Stage::magic;
                    break;
                }
                case Stage::descriptor: {
                    // the descriptor's size depends on its first byte
                    if (!_gather(in, end, 2)) {
                        return _more(final, "lz4: unexpected end in a frame header");
                    }
                    errc code = errc::invalid_header;
                    const char* wrong = _desc.read(_head, _have, code);
                    if (wrong) {
                        return _fail(code, wrong);
                    }
                    if (_desc.size == 0) {
                        const size_t need = 2 + ((_head[0] & 0x08) ? 8 : 0) + ((_head[0] & 0x01) ? 4 : 0) + 1;
                        if (!_gather(in, end, need)) {
                            return _more(final, "lz4: unexpected end in a frame header");
                        }
                        wrong = _desc.read(_head, _have, code);
                        if (wrong) {
                            return _fail(code, wrong);
                        }
                    }
                    _have = 0;
                    if (const char* d = lz4_dictionary_check(_desc, !_dictionary.empty(), _dictionary_id)) {
                        return _fail(errc::dictionary_required, d);
                    }
                    if (auto e = _make_window(lz4_block_bytes(_desc.block_id))) {
                        return *e;
                    }
                    _legacy = false;
                    _produced = 0;
                    _content.reset();
                    _start_history();
                    _stage = Stage::block_size;
                    break;
                }
                case Stage::block_size: {
                    if (_legacy && in == end && _have == 0 && final) {
                        ++_frames;   // the legacy frame ends with the input
                        return CodecStatus::done;
                    }
                    if (!_gather(in, end, 4)) {
                        return _more(final, "lz4: unexpected end at a block's size");
                    }
                    const uint32_t v = lz4_le32(_head);
                    _have = 0;
                    if (_legacy) {
                        if (v == Lz4Magic || v == Lz4LegacyMagic || lz4_skippable(v)) {
                            // another frame begins: its magic was read
                            ++_frames;
                            _head[0] = uint8_t(v);
                            _head[1] = uint8_t(v >> 8);
                            _head[2] = uint8_t(v >> 16);
                            _head[3] = uint8_t(v >> 24);
                            _have = 4;
                            _stage = Stage::magic;
                            break;
                        }
                        if (v > lz4_bound(Lz4LegacyBlock)) {
                            return _fail(errc::corrupt, "lz4: a legacy block larger than its bound");
                        }
                        _block_size = v;
                        _stored = false;
                    } else {
                        if (v == 0) {
                            _stage = _desc.content_checksum ? Stage::content_checksum : Stage::frame_end;
                            break;
                        }
                        _stored = v & Lz4Stored;
                        _block_size = v & ~Lz4Stored;
                        if (_block_size > _block_capacity) {
                            return _fail(errc::corrupt, "lz4: a block larger than the frame's block size");
                        }
                    }
                    _block_have = 0;
                    _block_at = _taken;
                    _stage = Stage::block_data;
                    break;
                }
                case Stage::block_data: {
                    const size_t want = _block_size + (_desc.block_checksum ? 4 : 0);
                    const uint8_t* data;
                    if (_block_have == 0 && size_t(end - in) >= want) {
                        data = in;   // the whole block is in the input
                        in += want;
                        _taken += want;
                    } else {
                        const size_t k = std::min(want - _block_have, size_t(end - in));
                        if (_block_have + k > _gathered) {
                            _gather_room(_block_have + k, want);
                        }
                        sgcl::detail::copy_bytes(_block.get() + _block_have, in, k);
                        in += k;
                        _taken += k;
                        _block_have += k;
                        if (_block_have < want) {
                            return _more(final, "lz4: unexpected end in a block");
                        }
                        data = _block.get();
                    }
                    if (_desc.block_checksum && hash::detail::xxh32(data, _block_size, 0) != lz4_le32(data + _block_size)) {
                        return _fail(errc::checksum, "lz4: a block's checksum does not match");
                    }
                    if (auto e = _decode_block(data)) {
                        return *e;
                    }
                    _stage = Stage::block_size;
                    break;
                }
                case Stage::content_checksum: {
                    if (!_gather(in, end, 4)) {
                        return _more(final, "lz4: unexpected end at the content checksum");
                    }
                    _have = 0;
                    if (lz4_le32(_head) != _content.value()) {
                        return _fail(errc::checksum, "lz4: the content checksum does not match");
                    }
                    _stage = Stage::frame_end;
                    break;
                }
                case Stage::frame_end: {
                    if (_desc.has_size && _produced != _desc.content_size) {
                        return _fail(errc::corrupt, "lz4: the content differs in size from the frame's header");
                    }
                    ++_frames;
                    _stage = Stage::magic;
                    break;
                }
            }
        }
    }

    auto Lz4FrameDecoder::_make_window(size_t n) noexcept -> optional<CodecStatus> {
        if (n > _max_memory) {
            return _fail(errc::too_large, "lz4: the frame's block size needs more memory than the limit allows");
        }
        if (_block_capacity != n) {
            _block_capacity = n;
            _history = 0;
        }
        if (!_window) {
            _make_room(0);
        }
        return nullopt;
    }

    void Lz4FrameDecoder::_make_room(size_t need, size_t made) noexcept {
        const size_t room = std::max(need, std::min(_block_capacity, std::max(_room * 2, size_t(16) << 10)));
        std::unique_ptr<uint8_t[]> w(new uint8_t[Lz4Window + room + Lz4OutSlack]);
        if (_window) {
            sgcl::detail::copy_bytes(w.get(), _window.get(), Lz4Window + made);
        }
        _window = std::move(w);
        _room = room;
    }

    void Lz4FrameDecoder::_gather_room(size_t have, size_t want) noexcept {
        const size_t cap = std::min(want, std::max({have, _gathered * 2, size_t(16) << 10}));
        std::unique_ptr<uint8_t[]> b(new uint8_t[cap]);
        if (_block_have) {
            sgcl::detail::copy_bytes(b.get(), _block.get(), _block_have);
        }
        _block = std::move(b);
        _gathered = cap;
    }

    auto Lz4FrameDecoder::_decode_block(const uint8_t* data) noexcept -> optional<CodecStatus> {
        size_t made = 0;
        if (_stored) {
            if (_block_size > _room) {
                _make_room(_block_size);
            }
            sgcl::detail::copy_bytes(_window.get() + Lz4Window, data, _block_size);
            made = _block_size;
        } else {
            // the most the block makes: 255 bytes per byte of it at most
            // (a match's length bytes), and never more than the frame's
            // block size. It is decoded into the room there is; where
            // the decoder finds a sequence past it, the room grows
            // (doubling, up to the most) and the block goes on from that
            // sequence (DESIGN 560)
            const size_t most = size_t(std::min<uint64_t>(_block_capacity, uint64_t(_block_size) * 255 + 64));
            size_t from = 0;
            for (;;) {
                uint8_t* const block = _window.get() + Lz4Window;
                const size_t end = std::min(_room, most);
                auto r = lz4_decode_block(data + from, _block_size - from, block + made, block + end, block - _history);
                if (r.status == Lz4Decoded::ok) {
                    made += r.written;
                    break;
                }
                if (r.status == Lz4Decoded::overflow && r.resume != SIZE_MAX && end < most && made + r.written + r.need <= most) {
                    made += r.written;
                    from += r.resume;
                    _make_room(made + r.need, made);
                    continue;
                }
                _taken = _block_at + from + r.at;
                return _fail(errc::corrupt, lz4_why(r.status));
            }
        }
        uint8_t* const block = _window.get() + Lz4Window;
        if (!_legacy) {
            if (_desc.content_checksum) {
                _content.update(span<const byte>(reinterpret_cast<const byte*>(block), made));
            }
            _produced += made;
            if (_desc.has_size && _produced > _desc.content_size) {
                return _fail(errc::corrupt, "lz4: the content is longer than the frame's header says");
            }
        }
        _out_begin = Lz4Window;
        _out_end = Lz4Window + made;
        return nullopt;
    }

    void Lz4FrameDecoder::_after_block() noexcept {
        const size_t made = _out_end - Lz4Window;
        if (!_legacy && _desc.linked) {
            const size_t keep = std::min(Lz4Window, _history + made);
            // move_bytes: the history kept and the block's end overlap
            // whenever the block is shorter than the window
            sgcl::detail::move_bytes(_window.get() + Lz4Window - keep, _window.get() + Lz4Window + made - keep, keep);
            _history = keep;
        }
        _out_begin = _out_end = 0;
    }
}

namespace sgcl::inline v1::compress::detail {
    auto Lz4FrameDecoder::_fail(errc code, const char* text) noexcept -> CodecStatus {
        error = code;
        error_text = text;
        return CodecStatus::failed;
    }
}
