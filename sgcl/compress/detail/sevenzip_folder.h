//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/compress/detail/bcj.h>
#include <sgcl/compress/detail/bcj2.h>
#include <sgcl/compress/detail/lzma_decoder.h>
#include <sgcl/compress/detail/ppmd7.h>
#include <sgcl/compress/detail/sevenzip_aes.h>
#include <sgcl/compress/detail/sevenzip_header.h>
#include <sgcl/compress/detail/source.h>
#include <sgcl/compress/detail/bzip2.h>
#include <sgcl/compress/detail/inflate.h>
#include <sgcl/compress/error.h>
#include <sgcl/compress/limits.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/hash/crc32.h>
#include <sgcl/io/error.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <exception>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace sgcl::inline v1::compress::detail {
    // A folder of a 7z archive decoded: its coders as a tree of pulls from
    // the output down — each coder reads what it needs from the coders or
    // the packed streams under it, as far as its output's size in the
    // header — so that the folder's output comes a piece at a time, in
    // plain memory the decoder owns. A decoder is made per use (a reader of
    // one entry decodes its folder from the start); the memory its coders
    // ask for is held against the limit before any is taken.
    namespace sevenzip_folder {
        using namespace sevenzip_format;

        // A failure as the decoder keeps it: plain data (the decoder lives
        // in plain memory), made a compress::error where it leaves
        struct Failure {
            errc code = errc::corrupt;
            uint64_t at = 0;
            std::string text;
            bool io = false;            // the source failed: its error's parts
            error_code io_code;
            std::string io_op;
            std::string io_path;

            SGCL_API error to_error() const noexcept;
        };

        struct Context {
            const Source* source = nullptr;
            sevenzip_aes::Keys* keys = nullptr;   // the password's keys, when one was given
            std::optional<Failure> failure;
            uint64_t origin = 0;   // the folder's first packed byte, for the messages
            // What the source's class threw under a read of this folder (the
            // failure stands for it on the way up; DESIGN 790). Plain memory,
            // so kept raw no longer than the read that caught it: the
            // decoder's holder in managed memory (an entry's reader, the
            // walk) takes it out at once (Decoder::take_thrown, RULES 3.4)
            std::exception_ptr thrown;

            SGCL_API bool fail(errc code, const std::string& text) noexcept;

            SGCL_API bool fail(const io::error& e, uint64_t at) noexcept;
        };

        // A coder's output, pulled; never past its size
        class Node {
        public:
            SGCL_INLINE_HOT Node(Context& c, uint64_t size) noexcept
            : _ctx(c), _size(size) {
            }

            virtual ~Node() = default;

            // Up to n bytes into out, got 0 at the end of the output;
            // false when the folder failed (the context holds the error)
            SGCL_API bool read(uint8_t* out, size_t n, size_t& got) noexcept;

            // Whether the output was read to its size
            SGCL_INLINE_HOT bool complete() const noexcept {
                return _done == _size;
            }

            // The bytes of the output not yet read
            SGCL_INLINE_HOT uint64_t left() const noexcept {
                return _size - _done;
            }

            // The node's plain memory: its object, its buffers and its
            // coder's tables, by their rooms (the decoder's holder counts
            // them, counted_engine.h)
            virtual size_t held_bytes() const noexcept = 0;   // lint-rules-grep: ok the node's kinds already answer _produce and _finish through the vtable; a table of their sizes would do its work by hand

        protected:
            // got 0: the coder ended
            virtual bool _produce(uint8_t* out, size_t n, size_t& got) noexcept = 0;

            // At the output's size: that the coder's data ends there too
            // (a damaged stream that decodes to the right bytes and then
            // goes on is caught here, as 7-Zip catches it)
            virtual bool _finish() noexcept {
                return true;
            }

            bool _past_size() noexcept {
                return _ctx.fail(errc::corrupt, "7z: a coder's data goes on past its size in the header");
            }

            Context& _ctx;
            uint64_t _size;
            uint64_t _done = 0;
            bool _checked = false;
        };

        // The input of a coder from the node under it, a block at a time;
        // the bytes not yet taken kept at the front when more come
        struct Feed {
            static constexpr size_t Capacity = size_t(64) << 10;

            Node* node = nullptr;
            std::vector<uint8_t> buffer;
            size_t begin = 0;
            size_t end = 0;
            bool ended = false;

            SGCL_INLINE_HOT const uint8_t* data() const noexcept {
                return buffer.data() + begin;
            }

            SGCL_INLINE_HOT size_t size() const noexcept {
                return end - begin;
            }

            SGCL_API bool fill() noexcept;

            SGCL_INLINE_HOT size_t held_bytes() const noexcept {
                return buffer.capacity();
            }
        };

        class PackNode final : public Node {
        public:
            SGCL_INLINE_HOT PackNode(Context& c, uint64_t offset, uint64_t size) noexcept
            : Node(c, size), _offset(offset) {
            }

            size_t held_bytes() const noexcept override {
                return sizeof(*this);
            }

        private:
            SGCL_API bool _produce(uint8_t* out, size_t n, size_t& got) noexcept override;

            uint64_t _offset;
        };

        class CopyNode final : public Node {
        public:
            SGCL_INLINE_HOT CopyNode(Context& c, uint64_t size, Node* in) noexcept
            : Node(c, size), _in(in) {
            }

            size_t held_bytes() const noexcept override {
                return sizeof(*this);
            }

        private:
            bool _produce(uint8_t* out, size_t n, size_t& got) noexcept override {
                return _in->read(out, n, got);
            }

            Node* _in;
        };

        // LZMA and LZMA2: a window of the dictionary (no larger than the
        // output), the output handed out from it
        template<class Decoder>
        class WindowNode final : public Node {
        public:
            SGCL_INLINE_HOT WindowNode(Context& c, uint64_t size, Node* in, size_t window) noexcept
            : Node(c, size), _window_size(std::max<size_t>(window, 1)) {
                _feed.node = in;
            }

            Decoder decoder;

            size_t held_bytes() const noexcept override {
                return sizeof(*this) + _feed.held_bytes() + _window_cap + decoder.held_bytes();
            }

        private:
            bool _produce(uint8_t* out, size_t n, size_t& got) noexcept override {
                for (;;) {
                    if (_from < _pos) {
                        got = std::min(n, _pos - _from);
                        sgcl::detail::copy_bytes(out, _window.get() + _from, got);
                        _from += got;
                        return true;
                    }
                    if (_ended) {
                        got = 0;
                        return true;
                    }
                    const size_t ring = _room();
                    const uint8_t* in = _feed.data();
                    size_t limit = std::min(ring, _pos + std::max<size_t>(n, size_t(64) << 10));
                    auto st = decoder.template decode<false>(_window.get(), ring, _pos, limit, in, in + _feed.size(), _feed.ended);
                    _feed.begin += size_t(in - _feed.data());
                    switch (st) {
                        case LzmaStatus::done:
                            _ended = true;
                            break;
                        case LzmaStatus::failed:
                            return _ctx.fail(decoder.error, decoder.error_text ? decoder.error_text : "7z: corrupt data");
                        case LzmaStatus::need_room:
                            break;
                        case LzmaStatus::need_input:
                            if (_from == _pos && !_feed.fill()) {
                                return false;
                            }
                            break;
                    }
                }
            }

            bool _finish() noexcept override {
                if (_from < _pos) {
                    // decoded past the size in the fill that reached it (the
                    // stream's end there too): bytes no reader was given (audit compress-b 4)
                    return _past_size();
                }
                while (!_ended) {
                    const size_t ring = _room();
                    const uint8_t* in = _feed.data();
                    auto st = decoder.template decode<false>(_window.get(), ring, _pos, _pos, in, in + _feed.size(), _feed.ended);
                    _feed.begin += size_t(in - _feed.data());
                    if (st == LzmaStatus::done) {
                        _ended = true;
                    } else if (st == LzmaStatus::failed) {
                        return _ctx.fail(decoder.error, decoder.error_text ? decoder.error_text : "7z: corrupt data");
                    } else if (st == LzmaStatus::need_room) {
                        return _past_size();
                    } else if (!_feed.fill()) {
                        return false;
                    }
                }
                return true;
            }

            Feed _feed;
            // The window's size now, with room at pos: it grows with what is
            // decoded, doubling up to its full size (the coder's dictionary
            // believed only as far as the data reaches, DESIGN 548 a), and
            // goes round only at that size
            size_t _room() noexcept {
                if (_pos == _window_cap) {
                    if (_window_cap < _window_size) {
                        size_t cap = std::min(_window_size, std::max(_window_cap * 2, size_t(64) << 10));
                        std::unique_ptr<uint8_t[]> w(new uint8_t[cap]);
                        if (_pos) {
                            sgcl::detail::copy_bytes(w.get(), _window.get(), _pos);
                        }
                        _window = std::move(w);
                        _window_cap = cap;
                    } else {
                        _pos = _from = 0;
                    }
                }
                return _window_cap;
            }

            std::unique_ptr<uint8_t[]> _window;
            size_t _window_size;      // its full size
            size_t _window_cap = 0;   // its size so far
            size_t _pos = 0;
            size_t _from = 0;
            bool _ended = false;
        };

        class PpmdNode final : public Node {
        public:
            SGCL_INLINE_HOT PpmdNode(Context& c, uint64_t size, Node* in, uint32_t order, uint32_t memory) noexcept
            : Node(c, size) {
                _feed.node = in;
                _decoder = std::make_unique<Ppmd7Decoder>();
                _decoder->reset(order, memory, size);
            }

            size_t held_bytes() const noexcept override {
                return sizeof(*this) + _feed.held_bytes() + sizeof(Ppmd7Decoder) + _decoder->held_bytes();
            }

        private:
            SGCL_API bool _produce(uint8_t* out, size_t n, size_t& got) noexcept override;

            bool _finish() noexcept override {
                return _decoder->finished_ok() || _ctx.fail(errc::corrupt, "7z: the PPMd data does not end at its size");
            }

            Feed _feed;
            std::unique_ptr<Ppmd7Decoder> _decoder;
        };

        // BCJ and Delta over the node under them
        class FilterNode final : public Node {
        public:
            SGCL_INLINE_HOT FilterNode(Context& c, uint64_t size, Node* in, const SimpleFilter& f) noexcept
            : Node(c, size), _in(in) {
                _chain.add(f);
            }

            size_t held_bytes() const noexcept override {
                return sizeof(*this) + _chain.held_bytes();
            }

        private:
            SGCL_API bool _produce(uint8_t* out, size_t n, size_t& got) noexcept override;

            // A filter keeps the size: at the output's size nothing is left
            // in the chain, and the node under it is at its own end (a
            // probe of one byte, which also checks that end) (audit compress-b 4)
            SGCL_API bool _finish() noexcept override;

            Node* _in;
            FilterChain _chain;
            bool _flushed = false;
        };

        class Bcj2Node final : public Node {
        public:
            SGCL_API Bcj2Node(Context& c, uint64_t size, Node* const* in) noexcept;

            size_t held_bytes() const noexcept override {
                return sizeof(*this) + _feed[0].held_bytes() + _feed[1].held_bytes() + _feed[2].held_bytes() + _feed[3].held_bytes();
            }

        private:
            SGCL_API bool _produce(uint8_t* out, size_t n, size_t& got) noexcept override;

            // Every stream used up: what the decoder has not taken of it, and
            // what its coder has not given (a probe of one byte, which also
            // checks the end of a stream it never read)
            SGCL_API bool _finish() noexcept override;

            Feed _feed[4];
            Bcj2Decoder _decoder;
        };

        // 7zAES: AES-256-CBC over whole blocks of the input; the output as
        // long as the header says (the padding of the last block dropped).
        // The key is made at the first read, not when the folder's
        // decoder is made: a walk that passes the entries by derives none
        // (audit compress-b 5)
        class AesNode final : public Node {
        public:
            SGCL_INLINE_HOT AesNode(Context& c, uint64_t size, Node* in, const sevenzip_aes::Props& props) noexcept
            : Node(c, size), _props(props) {
                _feed.node = in;
            }

            size_t held_bytes() const noexcept override {
                return sizeof(*this) + _feed.held_bytes() + (_cbc ? sizeof(sevenzip_aes::Cbc) : 0) + _plain.capacity();
            }

        private:
            SGCL_API bool _produce(uint8_t* out, size_t n, size_t& got) noexcept override;

            Feed _feed;
            sevenzip_aes::Props _props;
            std::unique_ptr<sevenzip_aes::Cbc> _cbc;   // made at the first read, with the key
            std::vector<uint8_t> _plain;
            size_t _from = 0;
            size_t _to = 0;
        };

        // Deflate and Deflate64: a window growing with the output to twice
        // the history the matches reach (32 KB, Deflate64's 64 KB), the
        // output handed out from it
        class DeflateNode final : public Node {
        public:
            SGCL_INLINE_HOT DeflateNode(Context& c, uint64_t size, Node* in, bool wide) noexcept
            : Node(c, size)
            , _state(std::make_unique<InflateState>())
            , _history(wide ? Window64Size : WindowSize)
            , _window(FirstWindowRoom + WindowSlack)
            , _wide(wide) {
                _feed.node = in;
                _state->reset();
            }

            size_t held_bytes() const noexcept override {
                return sizeof(*this) + _feed.held_bytes() + sizeof(InflateState) + _window.capacity();
            }

        private:
            SGCL_INLINE_HOT InflateStatus _inflate(const uint8_t*& in, size_t capacity) noexcept {
                const uint8_t* end = in + _feed.size();
                return _wide ? inflate64(*_state, in, end, _window.data(), _pos, capacity) : inflate(*_state, in, end, _window.data(), _pos, capacity);
            }

            // Room for the next piece: the window grown to twice the
            // history, then (everything handed out) the last of the history
            // kept; the room the window has
            SGCL_INLINE_HOT size_t _room() noexcept {
                size_t room = _window.size() - WindowSlack;
                if (_pos + WindowSlack > room && room < 2 * _history) {
                    grow_window(_window, _pos, _pos + WindowSlack, 2 * _history);
                    room = _window.size() - WindowSlack;
                }
                if (_pos + WindowSlack > room) {
                    size_t keep = std::min<size_t>(_pos, _history);
                    sgcl::detail::move_bytes(_window.data(), _window.data() + _pos - keep, keep);
                    _pos = _from = keep;
                }
                return room;
            }

            SGCL_API bool _produce(uint8_t* out, size_t n, size_t& got) noexcept override;

            SGCL_API bool _finish() noexcept override;

            Feed _feed;
            std::unique_ptr<InflateState> _state;
            size_t _history;
            std::vector<uint8_t> _window;
            bool _wide;
            size_t _pos = 0;
            size_t _from = 0;
            bool _ended = false;
        };

        // BZip2: the decoder writes into the output directly (a block comes
        // out only when the whole of it has been read)
        class Bzip2Node final : public Node {
        public:
            SGCL_INLINE_HOT Bzip2Node(Context& c, uint64_t size, Node* in) noexcept
            : Node(c, size)
            , _decoder(std::make_unique<Bzip2Decoder>()) {
                _feed.node = in;
                _decoder->reset();
            }

            size_t held_bytes() const noexcept override {
                return sizeof(*this) + _feed.held_bytes() + sizeof(Bzip2Decoder) + _decoder->held_bytes();
            }

        private:
            SGCL_API bool _produce(uint8_t* out, size_t n, size_t& got) noexcept override;

            SGCL_API bool _finish() noexcept override;

            Feed _feed;
            std::unique_ptr<Bzip2Decoder> _decoder;
        };

        SGCL_API const char* method_name(uint64_t m) noexcept;

        SGCL_API bool simple(uint64_t m, SimpleKind& k) noexcept;

        // What a coder's decoder takes, from its properties and its output's
        // size; false for a method the library does not decode (the text says which)
        SGCL_API bool memory(const Coder& c, uint64_t size, uint64_t& bytes, std::string& why) noexcept;

        class Decoder {
        public:
            // The folder's decoder, or its error
            SGCL_API Decoder(const Source& source, const Streams& streams, size_t folder, const limits& l, sevenzip_aes::Keys* keys = nullptr) noexcept;

            SGCL_INLINE_HOT const std::optional<Failure>& failure() const noexcept {
                return _ctx.failure;
            }

            // The exception the source's class threw under a read of the
            // folder, behind failure(); null when it threw none
            SGCL_INLINE_HOT const std::exception_ptr& thrown() const noexcept {
                return _ctx.thrown;
            }

            // That exception moved out (null after it): for a holder that
            // keeps it in managed memory, a StoredException
            SGCL_INLINE_HOT std::exception_ptr take_thrown() noexcept {
                return std::exchange(_ctx.thrown, nullptr);
            }

            SGCL_INLINE_HOT uint64_t size() const noexcept {
                return _folder.size();
            }

            SGCL_INLINE_HOT uint64_t done() const noexcept {
                return _done;
            }

            // Up to n bytes of the folder's output, got 0 at its end; the
            // folder's CRC checked at its last byte
            SGCL_API bool read(uint8_t* out, size_t n, size_t& got) noexcept;

            // n bytes decoded and dropped
            SGCL_API bool skip(uint64_t n) noexcept;

            // The plain memory the folder's coders hold, by their rooms: a
            // holder in managed memory counts it (counted_engine.h)
            SGCL_API size_t held_bytes() const noexcept;

        private:
            template<class N, class... A>
            SGCL_INLINE_HOT N* _make(A&&... a) noexcept {
                auto n = std::make_unique<N>(std::forward<A>(a)...);
                N* p = n.get();
                _nodes.push_back(std::move(n));
                return p;
            }

            // The node of coder c's output, its inputs made first
            SGCL_API Node* _build(const Streams& s, uint32_t c, uint32_t depth) noexcept;

            const Folder& _folder;
            Context _ctx;
            std::vector<std::unique_ptr<Node>> _nodes;
            Node* _main = nullptr;
            hash::crc32 _crc;
            uint64_t _done = 0;
            bool _check = false;
        };
    }
}
