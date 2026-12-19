//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// compress's decoders installed into crypto's OpenPGP reader (src/crypto/
// openpgp/hook.h): ZIP (raw DEFLATE), ZLIB and BZip2 of RFC 9580 §9.4, each
// fed a packet's data as it arrives and giving it back a window at a time.
// Installed when this object is linked; sgcl/compress/compress.h references
// it, so that a program that includes compress links it.
//
// What they hold is a plaintext: plain memory only (never the collector's
// heap), every block zeroed before it goes, a grown one too.
#include <sgcl/compress/detail/bzip2.h>
#include <sgcl/compress/detail/inflate.h>
#include <sgcl/compress/detail/stream.h>
#include <sgcl/core/detail/api.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/crypto/secure_zero.h>
#include <src/crypto/openpgp/hook.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>

namespace sgcl::inline v1::compress::detail {
    namespace {
        using crypto::openpgp::detail::Inflater;
        using Status = Inflater::Status;

        // DEFLATE (ZIP) or ZLIB (Format: FlateFormat, ZlibFormat). The
        // output goes to a window that holds the history a match may reach:
        // 4 KB at first, doubled as the data grows to 64 KB (twice the
        // history), then the last 32 KB moved to its front each time it
        // fills. A header or a trailer cut between two calls is gathered in
        // a few bytes of its own.
        template<class Format>
        class DeflateInflater final : public Inflater {
        public:
            DeflateInflater() noexcept {
                _state.reset();
            }

            ~DeflateInflater() override {
                crypto::detail::secure_zero(_window.data(), _window.size());
                crypto::detail::secure_zero_object(_state);
                crypto::detail::secure_zero(_part, sizeof _part);
            }

            Status decode(const uint8_t*& in, const uint8_t* end, bool final, const uint8_t*& out, size_t& n) noexcept override {
                out = nullptr;
                n = 0;
                for (;;) {
                    switch (_phase) {
                        case Phase::header:
                        case Phase::trailer: {
                            // the bytes there are, those gathered before first
                            Parsed r;
                            for (;;) {
                                r = _phase == Phase::header ? _format.header(_part, _parted) : _format.trailer(_part, _parted);
                                if (r.status != Parsed::more || in == end || _parted == sizeof _part) {
                                    break;
                                }
                                _part[_parted++] = *in++;
                            }
                            if (r.status == Parsed::failed) {
                                return Status::failed;
                            }
                            if (r.status == Parsed::more) {
                                return final || _parted == sizeof _part ? Status::failed : Status::need_input;
                            }
                            // ok: what it took is all gathered (one byte at a time)
                            _parted = 0;
                            if (_phase == Phase::trailer) {
                                _phase = Phase::end;
                                return Status::done;
                            }
                            if constexpr (requires { _format.dictionary_id; }) {
                                if (_format.dictionary_id) {
                                    return Status::failed;   // OpenPGP has no preset dictionary
                                }
                            }
                            _phase = Phase::data;
                            break;
                        }
                        case Phase::data: {
                            _make_room();
                            const size_t before = _pos;
                            const auto st = inflate(_state, in, end, _window.data(), _pos, _room);
                            n = _pos - before;
                            if (n) {
                                out = _window.data() + before;
                                _format.update(out, n);
                            }
                            if (st == InflateStatus::failed) {
                                return Status::failed;
                            }
                            if (st == InflateStatus::done) {
                                _phase = Phase::trailer;
                                if (n) {
                                    return Status::more;
                                }
                                break;
                            }
                            if (st == InflateStatus::need_input) {
                                if (n) {
                                    return final ? Status::more : Status::need_input;
                                }
                                return final ? Status::failed : Status::need_input;
                            }
                            if (n) {   // need_room: the window handed out first
                                return Status::more;
                            }
                            break;
                        }
                        case Phase::end:
                            return Status::done;
                    }
                }
            }

        private:
            enum class Phase : uint8_t { header, data, trailer, end };

            // Room for the next piece: the window grown (the old one
            // zeroed) up to twice the history, then its last 32 KB moved
            // to the front
            void _make_room() noexcept {
                if (_room && _pos + WindowSlack <= _room) {
                    return;
                }
                if (_room < 2 * WindowSize) {
                    const size_t room = _room ? std::min<size_t>(2 * _room, 2 * WindowSize) : FirstWindowRoom;
                    std::vector<uint8_t> w(room + WindowSlack);
                    if (_pos) {
                        sgcl::detail::copy_bytes(w.data(), _window.data(), _pos);
                    }
                    crypto::detail::secure_zero(_window.data(), _window.size());
                    _window.swap(w);
                    _room = room;
                    if (_pos + WindowSlack <= _room) {
                        return;
                    }
                }
                const size_t keep = std::min<size_t>(_pos, WindowSize);
                sgcl::detail::move_bytes(_window.data(), _window.data() + _pos - keep, keep);
                _pos = keep;
            }

            InflateState _state;
            Format _format;
            std::vector<uint8_t> _window;   // _room bytes and the slack the fast loop's copies may reach
            size_t _room = 0;
            size_t _pos = 0;    // the bytes in it
            uint8_t _part[8];   // a header or a trailer being gathered (ZLIB's: 2 + 4 bytes, 4 bytes)
            size_t _parted = 0;
            Phase _phase = Phase::header;
        };

        // BZip2: the decoder holds a block (up to 900 000 symbols) and
        // gives its bytes into 64 KB of output at a time
        class Bzip2Inflater final : public Inflater {
        public:
            static constexpr size_t Room = size_t(64) << 10;

            Bzip2Inflater() noexcept {
                _decoder.secret = true;
                _decoder.reset();
            }

            ~Bzip2Inflater() override {
                _decoder.wipe();
                crypto::detail::secure_zero(_out.data(), _out.size());
            }

            Status decode(const uint8_t*& in, const uint8_t* end, bool final, const uint8_t*& out, size_t& n) noexcept override {
                if (_out.empty()) {
                    _out.resize(Room);
                }
                size_t pos = 0;
                const auto st = _decoder.decode(in, end, final, _out.data(), pos, Room);
                out = _out.data();
                n = pos;
                switch (st) {
                    case Bzip2Status::need_input:
                        return Status::need_input;
                    case Bzip2Status::need_room:
                        return Status::more;
                    case Bzip2Status::done:
                        return Status::done;
                    case Bzip2Status::failed:
                        break;
                }
                return Status::failed;
            }

        private:
            Bzip2Decoder _decoder;
            std::vector<uint8_t> _out;
        };

        std::unique_ptr<Inflater> openpgp_inflater(uint8_t algorithm) {
            switch (algorithm) {
                case 1:
                    return std::make_unique<DeflateInflater<FlateFormat>>();
                case 2:
                    return std::make_unique<DeflateInflater<ZlibFormat>>();
                case 3:
                    return std::make_unique<Bzip2Inflater>();
                default:
                    return nullptr;
            }
        }

        const bool installed = [] {
            crypto::openpgp::detail::set_decompress(&openpgp_inflater);
            return true;
        }();
    }

    // declared SGCL_API in sgcl/compress/compress.h, which this unit does not
    // include (the umbrella of the module): the attribute is given here too,
    // or the definition is hidden in the shared library and the header's
    // inline openpgp_hooks_linked does not link in a program of it
    SGCL_API bool openpgp_hooks() noexcept {
        return installed;
    }
}
