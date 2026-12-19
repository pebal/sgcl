//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/net/grpc/detail/frame.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/compress/error.h>
#include <sgcl/compress/limits.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/detail/checked.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>
#include <sgcl/net/grpc/error.h>
#include <sgcl/net/http/headers.h>

#include <sgcl/net/grpc/detail/frame.h>
#include <src/core/detail/counted_memory.h>
#include <sgcl/compress/gzip.h>
#include <sgcl/encoding/base64.h>
#include <string>
#include <string_view>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <utility>

namespace sgcl::inline v1::net::grpc::detail {
    namespace {
        // The prefix and the body at p, PrefixSize + body.size() bytes; the
        // body at most MaxFrameBody (send_limit refuses a larger message,
        // and a compressed body past it is not taken)
        void put_frame(byte* p, span<const byte> body, uint8_t flags) noexcept {
            const uint32_t n = uint32_t(body.size());
            p[0] = byte(flags);
            p[1] = byte(uint8_t(n >> 24));
            p[2] = byte(uint8_t(n >> 16));
            p[3] = byte(uint8_t(n >> 8));
            p[4] = byte(uint8_t(n));
            if (!body.empty()) {
                copy_bytes(p + PrefixSize, body.data(), body.size());
            }
        }
    }

    vector<byte> frame(span<const byte> payload, bool gzip, uint8_t extra_flags) {
        vector<byte> packed;
        bool compressed = false;
        if (gzip && !payload.empty()) {
            packed = compress::gzip::compress(payload);
            compressed = packed.size() <= MaxFrameBody;   // else sent as it is (the caller's send_limit holds it)
        }
        const span<const byte> body = compressed ? span<const byte>(packed.data(), packed.size()) : payload;
        vector<byte> out(PrefixSize + body.size());
        put_frame(out.data(), body, uint8_t((compressed ? FlagCompressed : 0) | extra_flags));
        return out;
    }

    void PendingFrame::assign(span<const byte> payload, bool gzip) {
        vector<byte> packed;
        bool compressed = false;
        if (gzip && !payload.empty()) {
            packed = compress::gzip::compress(payload);
            compressed = packed.size() <= MaxFrameBody;   // else sent as it is (the caller's send_limit holds it)
        }
        const span<const byte> body = compressed ? span<const byte>(packed.data(), packed.size()) : payload;
        let_go();
        _data = static_cast<byte*>(sgcl::detail::counted_alloc(PrefixSize + body.size()));
        _size = PrefixSize + body.size();
        _at = 0;
        put_frame(_data, body, compressed ? FlagCompressed : 0);
    }

    size_t PendingFrame::take(span<byte> out) noexcept {
        const size_t n = std::min(out.size(), _size - _at);
        if (n) {
            copy_bytes(out.data(), _data + _at, n);
            _at += n;
            if (_at == _size) {
                let_go();   // the message read out: its block given back now (DESIGN 1402)
            }
        }
        return n;
    }

    void PendingFrame::let_go() noexcept {
        if (!_data) {
            return;
        }
        sgcl::detail::counted_free(_data, _size);
        _data = nullptr;
        _size = 0;
        _at = 0;
    }

    auto Deframer::next() -> expected<optional<Frame>, error> {
        if (_ready_at == _ready.size()) {
            if (_error) {
                return unexpected(*_error);
            }
            return optional<Frame>();
        }
        Frame f = std::move(_ready[_ready_at++]);
        if (_ready_at == _ready.size()) {
            if (_ready.capacity() > ReadyKeep) {
                _ready = vector<Frame>();
            } else {
                _ready.clear();
            }
            _ready_at = 0;
        }
        if (f.flags & FlagCompressed) {
            if (!_gzip) {
                return unexpected(error(code::internal, "a compressed message on a stream without grpc-encoding"));
            }
            compress::limits l;
            l.max_size = _limit ? _limit : (uint64_t(1) << 31);
            auto plain = compress::gzip::decompress(f.payload, l);
            if (!plain) {
                return unexpected(error(_limit && plain.error().code() == compress::errc::too_large ? code::resource_exhausted : code::internal,
                                        string::concat("a compressed message: ", plain.error().message().as_string_view())));
            }
            f.payload = std::move(*plain);
            f.flags = uint8_t(f.flags & ~FlagCompressed);
        }
        return optional<Frame>(std::move(f));
    }

    vector<byte> web_trailer(const http::headers& fields) {
        std::string block;
        for (auto f : fields) {
            std::string name(f.first.as_string_view());
            for (auto& c : name) {
                if (c >= 'A' && c <= 'Z') {
                    c = char(c + 32);
                }
            }
            block += name;
            block += ": ";
            block += f.second.as_string_view();
            block += "\r\n";
        }
        return frame(span<const byte>(reinterpret_cast<const byte*>(block.data()), block.size()), false, FlagTrailer);
    }

    optional<http::headers> parse_web_trailer(span<const byte> payload) {
        http::headers out;
        std::string_view s(reinterpret_cast<const char*>(payload.data()), payload.size());
        while (!s.empty()) {
            size_t end = s.find('\n');
            std::string_view line = s.substr(0, end);
            s = end == std::string_view::npos ? std::string_view() : s.substr(end + 1);
            if (!line.empty() && line.back() == '\r') {
                line.remove_suffix(1);
            }
            if (line.empty()) {
                continue;
            }
            size_t colon = line.find(':');
            if (colon == std::string_view::npos || colon == 0) {
                return nullopt;
            }
            std::string_view name = line.substr(0, colon), value = line.substr(colon + 1);
            if (!http::detail::is_token(name)) {
                return nullopt;
            }
            while (!value.empty() && (value.front() == ' ' || value.front() == '\t')) {
                value.remove_prefix(1);
            }
            while (!value.empty() && (value.back() == ' ' || value.back() == '\t')) {
                value.remove_suffix(1);
            }
            std::string lower(name);
            for (auto& c : lower) {
                if (c >= 'A' && c <= 'Z') {
                    c = char(c + 32);
                }
            }
            out.add(string(std::string_view(lower)), string(value));
        }
        return out;
    }
}

namespace sgcl::inline v1::net::grpc::detail {
    void Deframer::feed(span<const byte> data) {
        const uint8_t* p = reinterpret_cast<const uint8_t*>(data.data());
        size_t n = data.size();
        while (n && !_error) {
            if (_head_n < PrefixSize) {
                const size_t k = std::min(n, PrefixSize - _head_n);
                for (size_t i = 0; i < k; ++i) {
                    _head[_head_n + i] = p[i];
                }
                _head_n += k;
                p += k;
                n -= k;
                if (_head_n < PrefixSize) {
                    return;
                }
                const uint8_t flags = _head[0];
                const uint32_t len = (uint32_t(_head[1]) << 24) | (uint32_t(_head[2]) << 16) | (uint32_t(_head[3]) << 8) | uint32_t(_head[4]);
                if (_limit && len > _limit && !(flags & FlagTrailer)) {
                    _error = error(code::resource_exhausted, string::concat("a message of ", std::to_string(len), " bytes, over the limit of ", std::to_string(_limit)));
                    return;
                }
                if ((flags & FlagTrailer) && len > 64 * 1024) {
                    _error = error(code::internal, "a gRPC-Web trailer over 64 KB");
                    return;
                }
                _want = len;
                _payload = vector<byte>(IngressReserve{.declared = len, .arrived = n}.initial());   // what a prefix alone claims is not taken at its word
                _got = 0;
                if (len == 0) {
                    _complete();
                }
                continue;
            }
            if (_got == _payload.size()) {
                _grow();
            }
            const size_t k = std::min(n, _payload.size() - _got);
            copy_bytes(_payload.data() + _got, p, k);
            _got += k;
            p += k;
            n -= k;
            if (_got == _want) {
                _complete();
            }
        }
    }

    void Deframer::_complete() {
        Frame f;
        f.flags = _head[0];
        f.payload = std::move(_payload);
        _payload = vector<byte>();
        // the frames taken are dropped from the front once they are half
        // the list (moved once each, as many as were taken): a reader that
        // feeds before it takes everything keeps a list of what waits, not
        // of everything it ever read
        if (_ready_at != 0 && _ready_at * 2 >= _ready.size()) {
            _ready.erase(_ready.begin(), _ready.begin() + ptrdiff_t(_ready_at));
            _ready_at = 0;
        }
        _ready.push_back(std::move(f));
        _head_n = 0;
        _got = 0;
    }

    bool TextDecoder::feed(span<const byte> data, vector<byte>& out) {
        const char* p = reinterpret_cast<const char*>(data.data());
        for (size_t i = 0; i < data.size(); ++i) {
            const char c = p[i];
            if (c == '\r' || c == '\n' || c == ' ' || c == '\t') {
                continue;
            }
            _group[_n++] = c;
            if (_n == 4) {
                if (!_flush(out)) {
                    return false;
                }
            }
        }
        return true;
    }

    bool TextDecoder::_flush(vector<byte>& out) {
        _n = 0;
        byte three[3];
        auto r = encoding::base64::standard.decode_to(span<byte>(three, 3), std::string_view(_group, 4));
        if (!r) {
            return false;
        }
        const size_t old = out.size();
        out.resize(old + *r);
        for (size_t i = 0; i < *r; ++i) {
            out[old + i] = three[i];
        }
        return true;
    }

    vector<byte> web_text(span<const byte> data) {
        string t = encoding::base64::standard.encode(data);
        vector<byte> out(t.size());
        if (!t.empty()) {
            copy_bytes(out.data(), t.data(), t.size());
        }
        return out;
    }
}
