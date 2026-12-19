//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/vector.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/crypto/chacha20_poly1305.h>
#include <sgcl/crypto/secure_zero.h>

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// What crypto::age (age.h) reads and writes, apart from the keys: Bech32
// (BIP 173, as age writes its keys: no length limit), the unpadded
// standard base64 of the header with its canonical last character, the
// header's stanzas and MAC, the ASCII armor, and the payload's STREAM
// (age-encryption.org/v1 §Payload): chunks of 64 KiB of ChaCha20-Poly1305
// under the payload key, the nonce an 11-byte big-endian counter and a last
// byte of 1 for the last chunk, 0 before it.
//
// The payload's decoder is pushed bytes and gives plaintext, so the
// one-shot decrypt, the stream's read and its async_read share it; the
// encoder is pushed plaintext and gives the sealed chunks.
namespace sgcl::inline v1::crypto::detail::age {
    using Bytes = std::vector<unsigned char>;

    // What a stream's state keeps across calls — the plaintext opened and
    // not yet handed out, the bytes sealed and not yet written, the chunk
    // the opener or the sealer gathers, the header while it comes —
    // managed memory (RULES 3.2, 3.6): a state is managed and outlives its
    // stream's end when the program leaves it, and memory the collector
    // does not allocate is invisible to its trigger (DESIGN 871)
    using StreamBytes = sgcl::vector<byte>;

    SGCL_INLINE_HOT unsigned char* stream_data(StreamBytes& v) noexcept {
        return reinterpret_cast<unsigned char*>(v.data());
    }

    SGCL_INLINE_HOT const unsigned char* stream_data(const StreamBytes& v) noexcept {
        return reinterpret_cast<const unsigned char*>(v.data());
    }

    // Room for need bytes in v, its size kept: past the capacity a block of
    // the larger of need and twice the capacity, at most most (the caller's
    // bound) — a block per doubling, never one per call; a need past half of
    // most takes most at once (at most twice the need), so that a chunk's
    // buffer filled by one large read is not made again a byte later
    SGCL_INLINE_HOT size_t stream_block(size_t capacity, size_t need, size_t most) noexcept {
        const size_t twice = capacity > most / 2 ? most : 2 * capacity;
        const size_t block = need > twice ? need : twice;
        return need < most && need > most / 2 ? most : block;
    }

    SGCL_INLINE_HOT void stream_room(StreamBytes& v, size_t need, size_t most = SIZE_MAX) {
        if (need > v.capacity()) {
            v.reserve(stream_block(v.capacity(), need, most));
        }
    }

    // stream_room for a buffer of plaintext: a growth copies the bytes into
    // the new block and zeroes the old one over its whole room (what lay
    // past the size too: a reader's chunks handed out), which the sweep then
    // frees as it is (package 1426)
    SGCL_API void stream_room_zeroed(StreamBytes& v, size_t need, size_t most);

    // n bytes of p after v's last, grown as stream_room grows it
    SGCL_INLINE_HOT void stream_append(StreamBytes& v, const unsigned char* p, size_t n, size_t most = SIZE_MAX) {
        if (n == 0) {
            return;
        }
        const size_t at = v.size();
        stream_room(v, at + n, most);
        sgcl::detail::VectorOverwrite::resize(v, at + n);   // every new byte written below
        sgcl::detail::copy_bytes(v.data() + at, p, n);
    }

    inline constexpr std::string_view version_line = "age-encryption.org/v1";
    inline constexpr size_t chunk_size = size_t(64) << 10;
    inline constexpr size_t tag_size = 16;
    inline constexpr size_t max_header = size_t(1) << 20;   // a header past a mebibyte, its MAC line's newline
                                                            // included, is refused: in memory or streamed

    // --- Bech32 ---------------------------------------------------------------------------------

    inline constexpr char bech32_alphabet[] = "qpzry9x8gf2tvdw0s3jn54khce6mua7l";

    SGCL_API uint32_t bech32_polymod(const std::vector<uint8_t>& v) noexcept;

    SGCL_API std::vector<uint8_t> bech32_expand(std::string_view hrp);

    // hrp (lower case), '1', the data in 5-bit groups and the checksum; in
    // upper case when upper (an identity's)
    SGCL_API std::string bech32_encode(std::string_view hrp, const unsigned char* data, size_t n, bool upper);

    // The length of bech32_encode's text of n bytes, and the same text
    // written into out, which holds that many characters: an identity's
    // goes straight into the secret_bytes of its secret_text, no other
    // buffer holding its groups or characters
    SGCL_API size_t bech32_size(std::string_view hrp, size_t n) noexcept;
    SGCL_API void bech32_encode_to(char* out, std::string_view hrp, const unsigned char* data, size_t n, bool upper) noexcept;

    // The hrp in lower case and the bytes of text, or false: one case
    // throughout, a known character, the checksum, the padding bits zero
    SGCL_API bool bech32_decode(std::string_view text, std::string& hrp, Bytes& out);

    // --- base64 without padding, canonical ------------------------------------------------------

    inline constexpr char base64_alphabet[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

    SGCL_API std::string base64(const unsigned char* p, size_t n, bool padded = false);

    // The bytes of unpadded base64 (padded when padded): false for a
    // character outside the alphabet, a length no encoding has, bits past
    // the last byte that are not zero
    SGCL_API bool unbase64(std::string_view s, Bytes& out, bool padded = false);

    // --- the header -----------------------------------------------------------------------------

    struct Stanza {
        std::vector<std::string> args;   // the type first
        Bytes body;
    };

    // A stanza's lines: "-> " and the arguments, the body in lines of 64
    // characters, the last one shorter (empty when the body fills its lines)
    SGCL_API void write_stanza(std::string& out, const Stanza& s);

    // header_mac = HMAC-SHA-256 under HKDF-SHA-256(file key, "", "header")
    // of the header up to and including "---"
    SGCL_API void header_mac(const unsigned char* file_key, const unsigned char* header, size_t n, unsigned char* out);

    // The bytes write_header writes for the stanzas: the version line, each
    // stanza's line and its body in lines of 64 (the last shorter, empty when
    // the body fills its lines), the MAC line
    SGCL_API size_t header_bytes(const std::vector<Stanza>& stanzas) noexcept;

    // The whole header of the stanzas under file_key, the MAC line ending it
    SGCL_API std::string write_header(const std::vector<Stanza>& stanzas, const unsigned char* file_key);

    // An argument: VCHAR alone (§Header), not empty
    SGCL_API bool good_arg(std::string_view a) noexcept;

    // Whether s is canonical unpadded base64 as unbase64 reads it, nothing
    // decoded
    SGCL_API bool base64_ok(std::string_view s) noexcept;

    // A stanza of a header read: where its arguments' text (after "-> ")
    // and its body's base64 lie in the header's bytes, which a reader holds
    // to the MAC check anyway. The arguments are split and the body decoded
    // only for a stanza that is tried, so a header's stanzas cost 16 bytes
    // each (the memory survey of 2026-10-11, K4: a vector of std::string
    // arguments and a decoded body a stanza, 15-21 bytes a header byte)
    struct StanzaAt {
        uint32_t args = 0;          // "type a b", where it starts
        uint32_t args_size = 0;
        uint32_t body = 0;          // the body's first line, where it starts
        uint32_t body_chars = 0;    // its base64 characters, the newlines not counted
    };

    // A stanza read, over the bytes of the header it was read from
    class StanzaView {
    public:
        StanzaView(const unsigned char* header, const StanzaAt& at) noexcept
        : _h(header), _at(at) {
        }

        // The arguments, the type first: one at least
        SGCL_API size_t size() const noexcept;

        // The argument at i; empty past the last
        SGCL_API std::string_view operator[](size_t i) const noexcept;

        // The bytes the body holds, and the body decoded into out (checked
        // canonical when the header was read)
        size_t body_size() const noexcept {
            return size_t(_at.body_chars) * 3 / 4;
        }

        SGCL_API void body(Bytes& out) const;

    private:
        const unsigned char* _h;
        StanzaAt _at;

        std::string_view _args() const noexcept {
            return std::string_view(reinterpret_cast<const char*>(_h) + _at.args, _at.args_size);
        }
    };

    struct Header {
        vector<StanzaAt> stanzas;      // managed, as the reader's state (DESIGN 886)
        size_t mac_end = 0;            // the bytes the MAC is over: through "---"
        unsigned char mac[32] = {};
        size_t size = 0;               // the whole header with its last newline
    };

    // The header at p, of at most n bytes: 1 read, 0 when more bytes are
    // needed (no complete "---" line yet), -1 malformed with why. Whatever
    // the bytes, nothing past max_header is looked at: a header of more is
    // refused before its stanzas are unwrapped (each an X25519)
    SGCL_API int read_header(const unsigned char* p, size_t n, Header& h, std::string& why);

    // --- STREAM ---------------------------------------------------------------------------------

    inline void stream_nonce(uint64_t counter, bool last, unsigned char* nonce) noexcept {
        std::memset(nonce, 0, 12);
        for (int i = 0; i < 8; ++i) {
            nonce[10 - i] = (unsigned char)(counter >> (8 * i));
        }
        nonce[11] = last ? 1 : 0;
    }

    // The payload key: HKDF-SHA-256(file key, the payload's nonce, "payload")
    SGCL_API chacha20_poly1305 payload_key(const unsigned char* file_key, const unsigned char* nonce);

    // The number of chunks of a payload of len bytes (the nonce not
    // counted): every chunk but the last of chunk_size + tag_size bytes, the
    // last of tag_size bytes and more, empty only when it is the only one;
    // 0 for a length no payload has
    SGCL_API size_t payload_chunks(size_t len) noexcept;

    // A whole payload sealed at out (n + tag_size per chunk bytes: one
    // chunk at least, the last full when n is a multiple of chunk_size)
    SGCL_API void seal_payload(const chacha20_poly1305& key, const unsigned char* p, size_t n, unsigned char* out);

    // A whole payload of payload_chunks(len) chunks opened at out (len -
    // chunks * tag_size bytes); false with why at the first chunk that does
    // not authenticate
    SGCL_API bool open_payload(const chacha20_poly1305& key, const unsigned char* p, size_t len, size_t chunks, unsigned char* out, std::string& why);

    // Plaintext in, sealed chunks out: a chunk is sealed when more than a
    // chunk's bytes wait (so that it is known not to be the last), the last
    // one at finish. out grows once a call, by the chunks the call seals.
    // The buffer holds only what waits past the caller's bytes: a chunk it
    // completes is sealed from it and the buffer starts again at its front,
    // the whole chunks after it are sealed straight from the caller's bytes,
    // and the rest (at most a chunk) is copied in. Plaintext never moves
    // inside the buffer: a growth zeroes the old block over its room
    // (stream_room_zeroed), finish and the destructor zero the block over
    // its room, the chunks sealed from it included, so no block it lets go
    // of holds any; while it lives its block holds the chunk sealed last,
    // until the next is written over it (package 1426; on 0b2250ce1 a sealed
    // chunk was erased from the front, which left its plaintext past the
    // size, and a growth left the block before as it was)
    class StreamSealer {
    public:
        explicit StreamSealer(chacha20_poly1305&& key) noexcept
        : _key(std::move(key)) {
        }

        SGCL_API void push(const unsigned char* p, size_t n, StreamBytes& out);

        SGCL_API void finish(StreamBytes& out);

        // The chunks a push of n bytes seals, one each time more than a
        // chunk waits (push's own count): what it writes into out
        size_t sealed_by(size_t n) const noexcept {
            return n == 0 ? 0 : (_buffer.size() + n - 1) / chunk_size;
        }

        // zeroes the plaintext it held: at a reset when the stream's work
        // ends, or in the sweep of a writer never closed (a read and a
        // store of its buffer's bytes, which stay until the sweep ends;
        // docs/sgcl/core/README.md, rule 5)
        ~StreamSealer() {
            _wipe();
        }

    private:
        chacha20_poly1305 _key;
        StreamBytes _buffer;   // the plaintext not yet sealed: at most a chunk
        uint64_t _counter = 0;

        // n bytes of p after the buffer's last (n at most chunk_size - size)
        void _append(const unsigned char* p, size_t n) {
            if (n == 0) {
                return;
            }
            const size_t at = _buffer.size();
            stream_room_zeroed(_buffer, at + n, chunk_size);
            sgcl::detail::VectorOverwrite::resize(_buffer, at + n);   // every new byte written below
            sgcl::detail::copy_bytes(_buffer.data() + at, p, n);
        }

        // the buffer's block zeroed over its whole room (the chunks sealed
        // from it lie past its size until written over) and its size back
        // to 0: at finish and in the destructor, the block let go of after
        void _wipe() noexcept {
            if (_buffer.capacity() != 0) {
                secure_zero(stream_data(_buffer), _buffer.capacity());
            }
            _buffer.clear();
        }

        void _seal(const unsigned char* p, size_t n, bool last, StreamBytes& out) {
            unsigned char nonce[12];
            stream_nonce(_counter++, last, nonce);
            const size_t at = out.size();
            stream_room(out, at + n + tag_size);
            sgcl::detail::VectorOverwrite::resize(out, at + n + tag_size);   // written whole by seal_to
            _key.seal_to(span<byte>(out.data() + at, n + tag_size), span<const byte>(reinterpret_cast<const byte*>(nonce), 12),
                         span<const byte>(reinterpret_cast<const byte*>(p), n));
        }
    };

    // Sealed chunks in, plaintext out: a chunk is opened as not the last
    // when a byte past it has come, the bytes left at finish as the last.
    // out grows once a call, by the chunks the call opens, through
    // stream_room_zeroed, so no block a growth leaves holds plaintext (its
    // holder zeroes the block it lets go of, ReaderState::wipe_plain); a
    // chunk that does not open is zeroed where it was written (open_to) and
    // cut off
    class StreamOpener {
    public:
        explicit StreamOpener(chacha20_poly1305&& key) noexcept
        : _key(std::move(key)) {
        }

        // false with why on a chunk that does not open
        SGCL_API bool push(const unsigned char* p, size_t n, StreamBytes& out, std::string& why);

        SGCL_API bool finish(StreamBytes& out, std::string& why);

    private:
        chacha20_poly1305 _key;
        StreamBytes _buffer;   // the sealed bytes of the chunk to open: at most a chunk, its tag and a byte
        uint64_t _counter = 0;
        bool _done = false;

        SGCL_API bool _open(const unsigned char* p, size_t n, bool last, StreamBytes& out, std::string& why);
    };

    // --- the armor ------------------------------------------------------------------------------

    inline constexpr std::string_view armor_begin = "-----BEGIN AGE ENCRYPTED FILE-----";
    inline constexpr std::string_view armor_end = "-----END AGE ENCRYPTED FILE-----";

    SGCL_API std::string armor(const unsigned char* p, size_t n);

    // Whether the bytes begin with the armor (after whitespace)
    SGCL_API bool is_armored(const unsigned char* p, size_t n) noexcept;

    // The binary file of an armored one: lines of 64 characters, the last
    // shorter, padded base64, CRLF allowed, whitespace around
    SGCL_API bool dearmor(const unsigned char* p, size_t n, Bytes& out, std::string& why);
}
