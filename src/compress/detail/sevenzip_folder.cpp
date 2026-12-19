//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/compress/detail/sevenzip_folder.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/compress/detail/bcj.h>
#include <sgcl/compress/detail/bzip2.h>
#include <sgcl/compress/detail/inflate.h>
#include <sgcl/compress/detail/lzma2.h>
#include <sgcl/compress/detail/lzma_decoder.h>
#include <sgcl/compress/detail/ppmd7.h>
#include <sgcl/compress/detail/sevenzip_aes.h>
#include <sgcl/compress/detail/sevenzip_folder.h>
#include <sgcl/compress/detail/sevenzip_header.h>
#include <sgcl/compress/detail/source.h>
#include <sgcl/compress/detail/stream.h>
#include <sgcl/compress/error.h>
#include <sgcl/compress/limits.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/string.h>
#include <sgcl/crypto/secret.h>
#include <sgcl/io/error.h>

#include <algorithm>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <memory>
#include <string>
#include <utility>

namespace sgcl::inline v1::compress::detail {
    namespace sevenzip_folder {
        auto Failure::to_error() const noexcept -> error {
            if (io) {
                return error(io::error(io_code, string(io_op), string(io_path)), at);
            }
            return error(code, at, string(text));
        }

        bool Context::fail(errc code, const std::string& text) noexcept {
            if (!failure) {
                failure = Failure{code, origin, text, false, {}, {}, {}};
            }
            return false;
        }

        bool Context::fail(const io::error& e, uint64_t at) noexcept {
            if (!failure) {
                Failure f;
                f.code = errc::io;
                f.at = at;
                f.io = true;
                f.io_code = e.code();
                f.io_op.assign(e.op().data(), e.op().size());
                f.io_path.assign(e.path().data(), e.path().size());
                failure = std::move(f);
            }
            return false;
        }

        bool Node::read(uint8_t* out, size_t n, size_t& got) noexcept {
            got = 0;
            if (_ctx.failure) {
                return false;
            }
            size_t k = size_t(std::min<uint64_t>(n, _size - _done));
            if (k == 0) {
                // an output of no bytes has its end checked at its first read
                if (!_checked) {
                    _checked = true;
                    return _finish();
                }
                return true;
            }
            if (!_produce(out, k, got)) {
                return false;
            }
            if (got == 0) {
                return _ctx.fail(errc::corrupt, "7z: a coder's output ends before its size in the header");
            }
            _done += got;
            if (_done == _size) {
                _checked = true;
                if (!_finish()) {
                    return false;
                }
            }
            return true;
        }

        bool Feed::fill() noexcept {
            if (begin) {
                sgcl::detail::move_bytes(buffer.data(), buffer.data() + begin, end - begin);
                end -= begin;
                begin = 0;
            }
            // a block, or what the node has left when that is less (a
            // small folder's input needs no 64 KB)
            const size_t want = size_t(std::min<uint64_t>(Capacity, end + node->left()));
            if (buffer.size() < want) {
                buffer.resize(want);
            }
            size_t got;
            if (!node->read(buffer.data() + end, buffer.size() - end, got)) {
                return false;
            }
            end += got;
            ended = got == 0;
            return true;
        }

        bool PackNode::_produce(uint8_t* out, size_t n, size_t& got) noexcept {
            auto r = _ctx.source->read_at(out, n, _offset + _done, _ctx.thrown);
            if (!r) {
                return _ctx.fail(r.error(), _offset + _done);
            }
            got = *r;
            return true;
        }

        bool PpmdNode::_produce(uint8_t* out, size_t n, size_t& got) noexcept {
            size_t pos = 0;
            for (;;) {
                const uint8_t* in = _feed.data();
                auto st = _decoder->decode(out, pos, n, in, in + _feed.size(), _feed.ended);
                _feed.begin += size_t(in - _feed.data());
                if (st == LzmaStatus::failed) {
                    return _ctx.fail(_decoder->error, _decoder->error_text ? _decoder->error_text : "7z: corrupt data");
                }
                if (pos || st == LzmaStatus::done) {
                    got = pos;
                    return true;
                }
                if (st == LzmaStatus::need_input && !_feed.fill()) {
                    return false;
                }
            }
        }

        bool FilterNode::_produce(uint8_t* out, size_t n, size_t& got) noexcept {
            for (;;) {
                if (size_t r = _chain.ready_size()) {
                    got = std::min(n, r);
                    sgcl::detail::copy_bytes(out, _chain.ready(), got);
                    _chain.take(got);
                    return true;
                }
                if (_flushed) {
                    got = 0;
                    return true;
                }
                size_t room = _chain.room();
                size_t g;
                if (!_in->read(_chain.tail(), room, g)) {
                    return false;
                }
                if (g) {
                    _chain.pushed(g);
                    _chain.run(false);
                } else {
                    _chain.run(true);
                    _flushed = true;
                }
            }
        }

        bool FilterNode::_finish() noexcept {
            if (!_chain.drained()) {
                return _past_size();
            }
            uint8_t probe[1];
            size_t got = 0;
            if (!_in->read(probe, 1, got)) {
                return false;
            }
            return got == 0 || _past_size();
        }

        Bcj2Node::Bcj2Node(Context& c, uint64_t size, Node* const* in) noexcept
        : Node(c, size) {
            for (int k = 0; k < 4; ++k) {
                _feed[k].node = in[k];
            }
            _decoder.init(size);
        }

        bool Bcj2Node::_produce(uint8_t* out, size_t n, size_t& got) noexcept {
            for (;;) {
                got = _decoder.decode(out, n);
                if (got) {
                    return true;
                }
                if (_decoder.failed()) {
                    return _ctx.fail(_decoder.error, _decoder.error_text);
                }
                int k = _decoder.need();
                if (k < 0) {
                    return true;   // the end
                }
                Feed& f = _feed[k];
                f.begin = f.end - _decoder.left(k);
                if (!f.fill()) {
                    return false;
                }
                _decoder.feed(k, f.data(), f.size(), f.ended);
            }
        }

        bool Bcj2Node::_finish() noexcept {
            if (!_decoder.finished_ok()) {
                return _ctx.fail(errc::corrupt, "7z: the BCJ2 range coder does not end at zero");
            }
            for (int k = 0; k < 4; ++k) {
                Feed& f = _feed[k];
                size_t untaken = f.buffer.empty() ? 0 : _decoder.left(k);
                uint8_t probe[1];
                size_t got = 0;
                if (untaken || !f.node->read(probe, 1, got)) {
                    return untaken ? _past_size() : false;
                }
                if (got) {
                    return _past_size();
                }
            }
            return true;
        }

        bool AesNode::_produce(uint8_t* out, size_t n, size_t& got) noexcept {
            if (!_cbc) {
                auto key = crypto::detail::SecretAccess::make<32>();
                switch (_ctx.keys->get(_props, key)) {
                    case sevenzip_aes::Keys::Got::key:
                        break;
                    case sevenzip_aes::Keys::Got::over_budget:
                        return _ctx.fail(errc::too_large, "7z: the archive's key derivations pass the limit of 2^" +
                                                              std::to_string(std::countr_zero(sevenzip_aes::MaxTotalRounds)) + " rounds");
                    case sevenzip_aes::Keys::Got::cleared:
                        // the archive closed: its read answers as the read of a closed file does
                        return _ctx.fail(io::error(io::errc::closed, "read", "7z archive"), _ctx.origin);
                }
                _cbc = std::make_unique<sevenzip_aes::Cbc>(key, _props.iv);
                _plain.resize(Feed::Capacity);
            }
            for (;;) {
                if (_from < _to) {
                    got = std::min(n, _to - _from);
                    sgcl::detail::copy_bytes(out, _plain.data() + _from, got);
                    _from += got;
                    return true;
                }
                size_t whole = _feed.size() & ~size_t(15);
                if (whole == 0) {
                    if (_feed.ended) {
                        if (_feed.size()) {
                            return _ctx.fail(errc::corrupt, "7z: encrypted data not in whole blocks");
                        }
                        got = 0;
                        return true;
                    }
                    if (!_feed.fill()) {
                        return false;
                    }
                    continue;
                }
                sgcl::detail::copy_bytes(_plain.data(), _feed.data(), whole);
                _feed.begin += whole;
                _cbc->decrypt(_plain.data(), whole);
                _from = 0;
                _to = whole;
            }
        }

        bool DeflateNode::_produce(uint8_t* out, size_t n, size_t& got) noexcept {
            for (;;) {
                if (_from < _pos) {
                    got = std::min(n, _pos - _from);
                    sgcl::detail::copy_bytes(out, _window.data() + _from, got);
                    _from += got;
                    return true;
                }
                if (_ended) {
                    got = 0;
                    return true;
                }
                const size_t room = _room();
                const uint8_t* in = _feed.data();
                size_t before = _pos;
                auto st = _inflate(in, room);
                _feed.begin += size_t(in - _feed.data());
                if (st == InflateStatus::failed) {
                    return _ctx.fail(_state->error, _state->error_text ? _state->error_text : (_wide ? "7z: corrupt Deflate64 data" : "7z: corrupt Deflate data"));
                }
                if (st == InflateStatus::done) {
                    _ended = true;
                } else if (st == InflateStatus::need_input && _pos == before) {
                    if (_feed.ended) {
                        return _ctx.fail(errc::unexpected_end, (_wide ? "7z: the Deflate64 data ends early" : "7z: the Deflate data ends early"));
                    }
                    if (!_feed.fill()) {
                        return false;
                    }
                }
            }
        }

        bool DeflateNode::_finish() noexcept {
            if (_from < _pos) {
                return _past_size();   // decoded past the size, as WindowNode's (audit compress-b 4)
            }
            while (!_ended) {
                _room();
                const uint8_t* in = _feed.data();
                size_t before = _pos;
                auto st = _inflate(in, _pos);
                _feed.begin += size_t(in - _feed.data());
                if (st == InflateStatus::failed) {
                    return _ctx.fail(_state->error, _state->error_text ? _state->error_text : (_wide ? "7z: corrupt Deflate64 data" : "7z: corrupt Deflate data"));
                }
                if (st == InflateStatus::done) {
                    _ended = true;
                } else if (st == InflateStatus::need_room || _pos != before) {
                    return _past_size();
                } else if (_feed.ended) {
                    return _ctx.fail(errc::unexpected_end, (_wide ? "7z: the Deflate64 data ends early" : "7z: the Deflate data ends early"));
                } else if (!_feed.fill()) {
                    return false;
                }
            }
            return true;
        }

        bool Bzip2Node::_produce(uint8_t* out, size_t n, size_t& got) noexcept {
            size_t pos = 0;
            for (;;) {
                const uint8_t* in = _feed.data();
                auto st = _decoder->decode(in, in + _feed.size(), _feed.ended, out, pos, n);
                _feed.begin += size_t(in - _feed.data());
                if (st == Bzip2Status::failed) {
                    return _ctx.fail(_decoder->error, _decoder->error_text ? _decoder->error_text : "7z: corrupt BZip2 data");
                }
                if (pos || st == Bzip2Status::done) {
                    got = pos;
                    return true;
                }
                if (st == Bzip2Status::need_input && !_feed.fill()) {
                    return false;
                }
            }
        }

        bool Bzip2Node::_finish() noexcept {
            uint8_t none[1];
            for (;;) {
                size_t pos = 0;
                const uint8_t* in = _feed.data();
                auto st = _decoder->decode(in, in + _feed.size(), _feed.ended, none, pos, 0);
                _feed.begin += size_t(in - _feed.data());
                if (st == Bzip2Status::done) {
                    return true;
                }
                if (st == Bzip2Status::failed) {
                    return _ctx.fail(_decoder->error, _decoder->error_text ? _decoder->error_text : "7z: corrupt BZip2 data");
                }
                if (st == Bzip2Status::need_room) {
                    return _past_size();
                }
                if (!_feed.fill()) {
                    return false;
                }
            }
        }

        const char* method_name(uint64_t m) noexcept {
            switch (m) {
                case Copy: return "Copy";
                case Delta: return "Delta";
                case X86: return "BCJ";
                case Bcj2: return "BCJ2";
                case PowerPC: return "PPC";
                case Ia64: return "IA64";
                case Arm: return "ARM";
                case ArmThumb: return "ARMT";
                case Sparc: return "SPARC";
                case Arm64: return "ARM64";
                case Riscv: return "RISCV";
                case Lzma: return "LZMA";
                case Lzma2: return "LZMA2";
                case Ppmd: return "PPMd";
                case Deflate: return "Deflate";
                case Deflate64: return "Deflate64";
                case Bzip2: return "BZip2";
                case Aes: return "7zAES";
                default: return nullptr;
            }
        }

        bool simple(uint64_t m, SimpleKind& k) noexcept {
            switch (m) {
                case X86: k = SimpleKind::x86; return true;
                case PowerPC: k = SimpleKind::powerpc; return true;
                case Ia64: k = SimpleKind::ia64; return true;
                case Arm: k = SimpleKind::arm; return true;
                case ArmThumb: k = SimpleKind::armt; return true;
                case Sparc: k = SimpleKind::sparc; return true;
                case Arm64: k = SimpleKind::arm64; return true;
                case Riscv: k = SimpleKind::riscv; return true;
                case Delta: k = SimpleKind::delta; return true;
                default: return false;
            }
        }

        bool memory(const Coder& c, uint64_t size, uint64_t& bytes, std::string& why) noexcept {
            switch (c.method) {
                case Copy:
                    bytes = 0;
                    return true;
                case Lzma: {
                    LzmaProperties p;
                    if (c.props.size() < 5 || !LzmaProperties::from_byte(c.props[0], p)) {
                        why = "7z: invalid LZMA properties";
                        return false;
                    }
                    uint64_t d = std::max(le32(c.props.data() + 1), lzma_model::DictionaryMin);
                    bytes = std::min(d, size) + uint64_t(p.literal_probs()) * 2 + Feed::Capacity;
                    return true;
                }
                case Lzma2: {
                    uint32_t d;
                    if (c.props.size() < 1 || !lzma2_dictionary(c.props[0], d)) {
                        why = "7z: invalid LZMA2 properties";
                        return false;
                    }
                    bytes = std::min<uint64_t>(std::max(d, lzma_model::DictionaryMin), size) + (uint64_t(0x300) << 4) * 2 + Feed::Capacity;
                    return true;
                }
                case Ppmd: {
                    if (c.props.size() < 5) {
                        why = "7z: invalid PPMd properties";
                        return false;
                    }
                    uint32_t order = c.props[0];
                    uint32_t mem = le32(c.props.data() + 1);
                    if (order < ppmd::MinOrder || order > ppmd::MaxOrder || mem < ppmd::MinMemory || mem > ppmd::MaxMemory) {
                        why = "7z: invalid PPMd properties";
                        return false;
                    }
                    bytes = uint64_t(mem) + sizeof(Ppmd7) + Feed::Capacity;
                    return true;
                }
                case Bzip2:
                    bytes = uint64_t(8) << 20;
                    return true;
                case Deflate:
                    bytes = uint64_t(256) << 10;
                    return true;
                case Deflate64:
                    bytes = uint64_t(384) << 10;
                    return true;
                case Bcj2:
                    bytes = 4 * Feed::Capacity;
                    return true;
                case Aes:
                    bytes = 2 * Feed::Capacity;
                    return true;
                default: {
                    SimpleKind k;
                    if (simple(c.method, k)) {
                        bytes = FilterChain::Capacity;
                        return true;
                    }
                    const char* name = method_name(c.method);
                    if (c.method == Aes) {
                        why = "7z: encrypted data (7zAES) is not supported";
                    } else if (name) {
                        why = std::string("7z: method ") + name + " is not supported";
                    } else {
                        char hex[20];
                        std::snprintf(hex, sizeof(hex), "%llX", static_cast<unsigned long long>(c.method));
                        why = std::string("7z: unknown method ") + hex;
                    }
                    return false;
                }
            }
        }

        Decoder::Decoder(const Source& source, const Streams& streams, size_t folder, const limits& l, sevenzip_aes::Keys* keys) noexcept
        : _folder(streams.folders[folder]) {
            _ctx.source = &source;
            _ctx.keys = keys;
            const Folder& f = _folder;
            _ctx.origin = f.packed.empty() || f.first_pack >= streams.pack_offsets.size() ? 0 : streams.pack_offsets[f.first_pack];
            uint64_t total = 0;
            for (size_t i = 0; i < f.coders.size(); ++i) {
                uint64_t bytes;
                std::string why;
                if (!memory(f.coders[i], f.sizes[i], bytes, why)) {
                    _ctx.fail(why.find("invalid") != std::string::npos ? errc::corrupt : errc::unsupported, why);
                    return;
                }
                total += bytes;
            }
            for (auto& c : f.coders) {
                if (c.method != Aes) {
                    continue;
                }
                sevenzip_aes::Props p;
                if (!sevenzip_aes::parse(c.props, p)) {
                    _ctx.fail(errc::corrupt, "7z: invalid 7zAES properties");
                    return;
                }
                if (p.k > sevenzip_aes::MaxRounds && p.k != sevenzip_aes::NoHash) {
                    _ctx.fail(errc::too_large, "7z: a key derivation of 2^" + std::to_string(p.k) + " rounds, past the limit of 2^24");
                    return;
                }
                if (!keys || !keys->has_password()) {
                    _ctx.fail(errc::password_required, "7z: password required");
                    return;
                }
            }
            if (total > l.max_memory) {
                _ctx.fail(errc::too_large, "7z: the folder's decoders need more memory than the limit allows");
                return;
            }
            for (size_t p = 0; p < f.packed.size(); ++p) {
                size_t k = f.first_pack + p;
                if (streams.pack_offsets[k] > source.size || streams.pack_sizes[k] > source.size - streams.pack_offsets[k]) {
                    _ctx.fail(errc::corrupt, "7z: a packed stream past the archive's end");
                    return;
                }
            }
            _main = _build(streams, f.main, 0);
            _check = f.has_crc;
        }

        bool Decoder::read(uint8_t* out, size_t n, size_t& got) noexcept {
            got = 0;
            if (!_main) {
                return false;
            }
            if (!_main->read(out, n, got)) {
                return false;
            }
            if (_check) {
                _crc.update(span<const byte>(reinterpret_cast<const byte*>(out), got));
            }
            _done += got;
            if (_check && _done == size() && got) {
                _check = false;
                if (_crc.value() != _folder.crc) {
                    return _ctx.fail(errc::checksum, "7z: the folder's CRC-32 does not match its data");
                }
            }
            return true;
        }

        bool Decoder::skip(uint64_t n) noexcept {
            uint8_t scrap[16384];
            while (n) {
                size_t got;
                if (!read(scrap, size_t(std::min<uint64_t>(n, sizeof(scrap))), got)) {
                    return false;
                }
                if (got == 0) {
                    return _ctx.fail(errc::corrupt, "7z: a folder shorter than its streams");
                }
                n -= got;
            }
            return true;
        }

        size_t Decoder::held_bytes() const noexcept {
            size_t n = _nodes.capacity() * sizeof(std::unique_ptr<Node>);
            for (const auto& node : _nodes) {
                n += node->held_bytes();
            }
            return n;
        }

        auto Decoder::_build(const Streams& s, uint32_t c, uint32_t depth) noexcept -> Node* {
            const Folder& f = _folder;
            if (depth > f.coders.size()) {
                _ctx.fail(errc::corrupt, "7z: coders bound in a cycle");
                return nullptr;
            }
            const Coder& coder = f.coders[c];
            Node* in[MaxStreams];
            for (uint32_t j = 0; j < coder.inputs; ++j) {
                uint32_t index = coder.first_input + j;
                in[j] = nullptr;
                for (auto& b : f.binds) {
                    if (b.first == index) {
                        // a level a coder: a folder holds at most MaxCoders (32)
                        // of them (the header's reader refuses more), and the
                        // depth test above ends a cycle, so 32 levels at most
                        // whatever the archive, a frame of MaxStreams pointers;
                        // 128 KB: CompressRecursionRows.SevenZipCoderChainOnASmallStack
                        // rules-lint: ok depth <= MaxCoders (32) levels, the coders a folder may hold (HeaderReader::_folder)
                        in[j] = _build(s, b.second, depth + 1);
                        if (!in[j]) {
                            return nullptr;
                        }
                    }
                }
                if (in[j]) {
                    continue;
                }
                for (size_t p = 0; p < f.packed.size(); ++p) {
                    if (f.packed[p] == index) {
                        size_t k = f.first_pack + p;
                        in[j] = _make<PackNode>(_ctx, s.pack_offsets[k], s.pack_sizes[k]);
                    }
                }
                if (!in[j]) {
                    _ctx.fail(errc::corrupt, "7z: a coder's input bound to nothing");
                    return nullptr;
                }
            }
            uint64_t size = f.sizes[c];
            if (coder.inputs != (coder.method == Bcj2 ? 4u : 1u)) {
                _ctx.fail(errc::corrupt, "7z: a coder with the wrong number of inputs");
                return nullptr;
            }
            SimpleKind kind;
            switch (coder.method) {
                case Copy:
                    return _make<CopyNode>(_ctx, size, in[0]);
                case Lzma: {
                    LzmaProperties p;
                    LzmaProperties::from_byte(coder.props[0], p);
                    p.dictionary = le32(coder.props.data() + 1);
                    uint64_t window = std::min<uint64_t>(std::max(p.dictionary, lzma_model::DictionaryMin), size);
                    auto* n = _make<WindowNode<LzmaDecoder>>(_ctx, size, in[0], size_t(window));
                    n->decoder.reset(p, size);
                    return n;
                }
                case Lzma2: {
                    uint32_t d;
                    lzma2_dictionary(coder.props[0], d);
                    uint64_t window = std::min<uint64_t>(std::max(d, lzma_model::DictionaryMin), size);
                    auto* n = _make<WindowNode<Lzma2Decoder>>(_ctx, size, in[0], size_t(window));
                    // distances no farther than the window, which holds the whole output when smaller
                    n->decoder.reset(uint32_t(window));
                    return n;
                }
                case Ppmd:
                    return _make<PpmdNode>(_ctx, size, in[0], coder.props[0], le32(coder.props.data() + 1));
                case Bzip2:
                    return _make<Bzip2Node>(_ctx, size, in[0]);
                case Deflate:
                    return _make<DeflateNode>(_ctx, size, in[0], false);
                case Deflate64:
                    return _make<DeflateNode>(_ctx, size, in[0], true);
                case Bcj2:
                    return _make<Bcj2Node>(_ctx, size, in);
                case Aes: {
                    sevenzip_aes::Props p;
                    sevenzip_aes::parse(coder.props, p);
                    return _make<AesNode>(_ctx, size, in[0], p);
                }
                default:
                    if (simple(coder.method, kind)) {
                        SimpleFilter filter;
                        if (kind == SimpleKind::delta) {
                            filter.init(kind, false, 0, coder.props.empty() ? 1 : uint32_t(coder.props[0]) + 1);
                        } else {
                            uint32_t start = coder.props.size() >= 4 ? le32(coder.props.data()) : 0;
                            filter.init(kind, false, start);
                        }
                        return _make<FilterNode>(_ctx, size, in[0], filter);
                    }
                    _ctx.fail(errc::unsupported, "7z: unsupported method");
                    return nullptr;
            }
        }
    }
}
