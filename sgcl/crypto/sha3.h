//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/detail/cpu.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/family.h>
#include <sgcl/crypto/constant_time.h>
#include <sgcl/crypto/detail/bytes.h>
#include <sgcl/crypto/detail/keccak.h>
#include <sgcl/crypto/detail/paths.h>
#include <sgcl/crypto/secret.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/array.h>
#include <sgcl/core/vector.h>
#include <sgcl/crypto/secure_zero.h>
#include <sgcl/hash/family.h>
#include <sgcl/hash/mixin/hasher.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>

// SHA-3 (FIPS 202), Go's crypto/sha3: the four digests SHA3-224, -256, -384
// and -512, and the two extendable-output functions SHAKE128 and SHAKE256;
// on the same sponge cSHAKE and KMAC (SP 800-185), and on its 12-round
// form TurboSHAKE and KangarooTwelve (RFC 9861, KT128 and KT256).
// All six are the Keccak-f[1600] sponge, differing in the rate (the bytes
// of the state a block fills) and in the domain bits of the padding; a
// digest of SHA-3 is not a digest of Keccak (Ethereum's Keccak-256 pads
// otherwise and has other values).
//
// A digest is a hasher in the shape of the hash module's
// (hash::mixin::hasher). A SHAKE is not: its output has no fixed length, it
// is read — read(n) as many bytes as asked, and read again for the bytes
// after them — and once read it takes no more input.
//
// Each holds the state of 200 bytes and a position, a plain value that a
// copy branches. On arm64 the permutation runs on the SHA-3 instructions of
// ARMv8.2 (detail/keccak.h).
namespace sgcl::inline v1::crypto {
    namespace detail {
        // The four digests of SHA-3: one sponge, the rate 200 - 2 * size
        template<class Derived, size_t Size>
        class Sha3 : public hash::mixin::hasher<Derived> {
            friend struct HashAccess;

        public:
            using families = sgcl::families<hash::family::hasher>;
            using hash::mixin::hasher<Derived>::update;

            static constexpr size_t digest_size = Size;
            static constexpr size_t block_size = 200 - 2 * Size;

            SGCL_INLINE_HOT Sha3() noexcept {
                _state.init();
            }

            SGCL_INLINE_HOT void update(span<const byte> data) noexcept {
                _state.absorb(bytes(data.data()), data.size());
            }

            // The digest of everything so far; the hasher goes on
            SGCL_INLINE_HOT array<byte, Size> value() const noexcept {
                Sha3 h = *this;
                array<byte, Size> out;
                h._finish(bytes(out.data()));
                return out;
            }

            SGCL_INLINE_HOT array<byte, Size> digest() const noexcept {
                return value();
            }

            SGCL_INLINE_HOT void reset() noexcept {
                _state.init();
            }

        private:
            KeccakSponge<block_size> _state;

            // the domain bits 01 and the padding: the first byte 0x06
            SGCL_INLINE_HOT void _finish(unsigned char* out) noexcept {
                _state.pad(0x06);
                _state.squeeze(out, Size);
            }
        };

        // The stack under a one-shot XOF's own frame (Shake::_once,
        // Kangaroo::_once), keccak_frames of it (detail/keccak.h), zeroed
        // where the permutation runs the portable road. Not on arm64's SHA3
        // road, the main road (DESIGN 588: a one-shot of public data pays
        // nothing there): its frames spill lanes too (keccak.h), but
        // Crypto_SecretResidue.XofOneShotsLeaveNoOutput finds nothing of a
        // one-shot's output below its frame on that road. A digest of a
        // secret is cleared on both roads (secret_digest.h; DESIGN 1484)
        SGCL_INLINE_HOT void keccak_clear_stack() noexcept {
#if defined(SGCL_CRYPTO_ARM64)
            if (sgcl::detail::cpu::sha3()) {
                return;
            }
#endif
            secure_zero_stack<keccak_frames>();
        }

        // SHAKE128 and SHAKE256: the sponge of rate 168 or 136, absorbing
        // until the first read, squeezing after it; cSHAKE and TurboSHAKE
        // the same with another first byte of the padding (the domain) and,
        // for TurboSHAKE, 12 rounds
        template<size_t Rate, unsigned Rounds = 24>
        class Shake {
        public:
            static constexpr size_t block_size = Rate;

            SGCL_INLINE_HOT Shake() noexcept {
                _state.init();
            }

            // Bytes or text, the forms a hasher's update() takes. After the
            // first read the input is closed: std::invalid_argument
            SGCL_INLINE_HOT void update(span<const byte> data) {
                if (_reading) {
                    throw invalid_argument("sgcl::crypto::shake: update after read");
                }
                _state.absorb(bytes(data.data()), data.size());
            }

            // The next n bytes of the output, as many as asked: the first
            // read ends the input, and each read goes on where the last one
            // stopped (two reads of 16 give the bytes of one read of 32).
            // Taken as a secret (SHAKE derives keys as often as not): up to
            // 64 bytes in the secret_bytes itself; read_to for a buffer of
            // one's own
            SGCL_INLINE_HOT secret_bytes read(size_t n) noexcept {
                secret_bytes out(n);
                read_to(out.as_span());
                return out;
            }

            // The next out.size() bytes of the output into out, no
            // allocation
            SGCL_INLINE_HOT void read_to(span<byte> out) noexcept {
                if (!_reading) {
                    _state.pad(_domain);   // SHAKE's domain bits 1111 and the padding: 0x1f
                    _reading = true;
                }
                _state.squeeze(bytes(out.data()), out.size());
            }

            // As new: the input open again
            SGCL_INLINE_HOT void reset() noexcept {
                _state.init();
                _reading = false;
            }

        protected:
            KeccakSponge<Rate, Rounds> _state;
            unsigned char _domain = 0x1f;
            bool _reading = false;

            // A one-shot's read: the sponge zeroed after it, its rate
            // holding the output's first block (DESIGN 1484)
            SGCL_INLINE_HOT secret_bytes _read_once(size_t n) noexcept {
                secret_bytes out = read(n);
                secure_zero_object(_state);
                return out;
            }

            // A one-shot of X(a...) over data, made, read and zeroed in a
            // frame of its own below the caller (the squeeze keeps lanes of
            // the output in the frame it is inlined into), the stack under
            // it cleared after on the portable road (DESIGN 1484)
            template<class X, class... A>
            SGCL_NOINLINE static secret_bytes _once_frame(span<const byte> data, size_t n, const A&... a)
                noexcept(noexcept(X(a...))) {
                X x(a...);
                x.update(data);
                return x._read_once(n);
            }

            template<class X, class... A>
            SGCL_INLINE_HOT static secret_bytes _once(span<const byte> data, size_t n, const A&... a)
                noexcept(noexcept(X(a...))) {
                secret_bytes out = _once_frame<X>(data, n, a...);
                keccak_clear_stack();
                return out;
            }
        };

        // SP 800-185 §2.3: left_encode(x) is the bytes of x big-endian, no
        // leading zero (one byte for 0), after their count; right_encode
        // the same with the count after them. out holds 9 bytes; the length
        SGCL_INLINE_HOT size_t sp800_185_left_encode(uint64_t x, unsigned char* out) noexcept {
            size_t n = 1;
            while (n < 8 && (x >> (8 * n)) != 0) {
                ++n;
            }
            out[0] = (unsigned char)n;
            for (size_t i = 0; i < n; ++i) {
                out[1 + i] = (unsigned char)(x >> (8 * (n - 1 - i)));
            }
            return n + 1;
        }

        SGCL_INLINE_HOT size_t sp800_185_right_encode(uint64_t x, unsigned char* out) noexcept {
            unsigned char t[9];
            const size_t n = sp800_185_left_encode(x, t);
            sgcl::detail::copy_bytes(out, t + 1, n - 1);
            out[n - 1] = t[0];
            return n;
        }

        // encode_string(s) into the sponge: left_encode of its length in
        // bits, then its bytes
        template<class Sponge>
        void sp800_185_absorb_string(Sponge& sponge, span<const byte> s) noexcept {
            unsigned char e[9];
            const size_t n = sp800_185_left_encode(uint64_t(s.size()) * 8, e);
            sponge.absorb(e, n);
            sponge.absorb(bytes(s.data()), s.size());
        }

        // bytepad's zeros: the block filled to its end, which XORs nothing,
        // so the permutation alone when the block was begun
        template<class Sponge>
        SGCL_INLINE_HOT void sp800_185_pad_block(Sponge& sponge) noexcept {
            if (sponge.pos != 0) {
                keccak_permute(sponge.a);
                sponge.pos = 0;
            }
        }

        // bytepad(encode_string(N) || encode_string(S), rate), cSHAKE's
        // prefix (§3.3), into a fresh sponge
        template<class Sponge>
        void cshake_prefix(Sponge& sponge, span<const byte> function_name, span<const byte> customization) noexcept {
            unsigned char e[9];
            const size_t n = sp800_185_left_encode(Sponge::rate, e);
            sponge.absorb(e, n);
            sp800_185_absorb_string(sponge, function_name);
            sp800_185_absorb_string(sponge, customization);
            sp800_185_pad_block(sponge);
        }

        // cSHAKE128 and cSHAKE256 (SP 800-185 §3): SHAKE after the prefix
        // of the function name and the customization, the domain bits 00
        // (0x04); with both empty, SHAKE itself
        template<size_t Rate>
        class Cshake : public Shake<Rate> {
        public:
            explicit Cshake(span<const byte> customization, span<const byte> function_name) noexcept {
                if (!customization.empty() || !function_name.empty()) {
                    cshake_prefix(this->_state, function_name, customization);
                    this->_domain = 0x04;
                }
                _start = this->_state;
            }

            // As new: the input open again, the customization kept
            SGCL_INLINE_HOT void reset() noexcept {
                this->_state = _start;
                this->_reading = false;
            }

        private:
            KeccakSponge<Rate> _start;
        };

        // KMAC128 and KMAC256 (SP 800-185 §4): cSHAKE with the function name
        // "KMAC" over bytepad(encode_string(K), rate), the message and
        // right_encode of the tag's length in bits
        template<class Derived, size_t Rate>
        class Kmac : public hash::mixin::hasher<Derived> {
        public:
            using hash::mixin::hasher<Derived>::update;

            static constexpr size_t block_size = Rate;

            // A key of any length (SP 800-185 asks for at least the
            // security strength: 16 bytes for KMAC128, 32 for KMAC256), the
            // tag's length in bytes (1 or more; 0 is std::invalid_argument)
            // and a customization string
            Kmac(span<const byte> key, size_t tag_size, span<const byte> customization) {
                if (tag_size == 0) {
                    throw invalid_argument("sgcl::crypto::kmac: a tag of 0 bytes");
                }
                static constexpr unsigned char name[4] = {'K', 'M', 'A', 'C'};
                _start.init();
                cshake_prefix(_start, span<const byte>(reinterpret_cast<const byte*>(name), 4), customization);
                unsigned char e[9];
                const size_t n = sp800_185_left_encode(Rate, e);
                _start.absorb(e, n);
                sp800_185_absorb_string(_start, key);
                sp800_185_pad_block(_start);
                _state = _start;
                _tag = tag_size;
            }

            Kmac(const Kmac&) = delete;
            Kmac& operator=(const Kmac&) = delete;

            // The object moved from is zeroed: its tag size 0
            SGCL_INLINE_HOT Kmac(Kmac&& other) noexcept
            : _start(other._start), _state(other._state), _tag(other._tag) {
                other._wipe();
            }

            SGCL_INLINE_HOT Kmac& operator=(Kmac&& other) noexcept {
                if (this != &other) {
                    _start = other._start;
                    _state = other._state;
                    _tag = other._tag;
                    other._wipe();
                }
                return *this;
            }

            SGCL_INLINE_HOT ~Kmac() {
                _wipe();
            }

            SGCL_INLINE_HOT void update(span<const byte> data) noexcept {
                _state.absorb(bytes(data.data()), data.size());
            }

            // The tag of the message so far, tag_size() bytes; the MAC goes on
            vector<byte> value() const {
                vector<byte> out(_tag);
                _finish(bytes(out.data()));
                return out;
            }

            SGCL_INLINE_HOT vector<byte> digest() const {
                return value();
            }

            // As just made with the key: the message dropped
            SGCL_INLINE_HOT void reset() noexcept {
                _state = _start;
            }

            // Whether tag is the tag of the message so far, compared in
            // constant time; a tag of another length than tag_size() is
            // false (KMAC binds the length into the tag: a tag of 16 bytes
            // is not the first half of one of 32)
            [[nodiscard]] bool verify(span<const byte> tag) const noexcept {
                if (tag.size() != _tag || _tag == 0) {
                    return false;
                }
                unsigned char mine[64];
                bool ok = true;
                size_t done = 0;
                KeccakSponge<Rate> s = _state;
                _close(s);
                while (done < _tag) {
                    const size_t take = std::min(_tag - done, sizeof mine);
                    s.squeeze(mine, take);
                    ok &= constant_time::equal(span<const byte>(reinterpret_cast<const byte*>(mine), take),
                                               span<const byte>(tag.data() + done, take));
                    done += take;
                }
                secure_zero(mine, sizeof mine);
                secure_zero_object(s);
                return ok;
            }

            // The tag's length in bytes; 0 after a move
            SGCL_INLINE_HOT size_t tag_size() const noexcept {
                return _tag;
            }

        protected:
            KeccakSponge<Rate> _start;   // after the prefix and the key: where a message starts
            KeccakSponge<Rate> _state;
            size_t _tag = 0;

            Kmac(const Kmac& other, int) noexcept
            : _start(other._start), _state(other._state), _tag(other._tag) {
            }

            void _close(KeccakSponge<Rate>& s) const noexcept {
                unsigned char e[9];
                const size_t n = sp800_185_right_encode(uint64_t(_tag) * 8, e);
                s.absorb(e, n);
                s.pad(0x04);
            }

            void _finish(unsigned char* out) const noexcept {
                KeccakSponge<Rate> s = _state;
                _close(s);
                s.squeeze(out, _tag);
                secure_zero_object(s);
            }

            SGCL_INLINE_HOT void _wipe() noexcept {
                secure_zero_object(_start);
                secure_zero_object(_state);
                _tag = 0;
            }
        };

        // KangarooTwelve (RFC 9861 §3) on TurboSHAKE of rate Rate, chaining
        // values of CvSize bytes: S = M || C || length_encode(|C|) cut into
        // chunks of 8192 bytes; one chunk alone is TurboSHAKE(S, 0x07);
        // more make a tree of one level, the first chunk, 0x03 and seven
        // zeros, the chaining value of each chunk after it
        // (TurboSHAKE(chunk, 0x0B, CvSize)), length_encode of their number
        // and 0xFF 0xFF, through TurboSHAKE(·, 0x06). The leaves are
        // independent: two at a time in the two lanes of the vector
        // registers when an update brings two whole ones (keccak_absorb2)
        template<size_t Rate, size_t CvSize>
        class Kangaroo {
        public:
            static constexpr size_t chunk_size = 8192;

            explicit Kangaroo(span<const byte> customization)
            : _custom(customization.data(), customization.data() + customization.size()) {
                _clear();
            }

            // Bytes or text; after the first read std::invalid_argument
            void update(span<const byte> data) {
                if (_reading) {
                    throw invalid_argument("sgcl::crypto::kt: update after read");
                }
                _absorb(bytes(data.data()), data.size());
            }

            // The next n bytes of the output, as shake's read gives them
            secret_bytes read(size_t n) noexcept {
                secret_bytes out(n);
                read_to(out.as_span());
                return out;
            }

            void read_to(span<byte> out) noexcept {
                if (!_reading) {
                    _close();
                    _reading = true;
                }
                _final.squeeze(bytes(out.data()), out.size());
            }

            // As new: the input open again, the customization kept
            SGCL_INLINE_HOT void reset() noexcept {
                _clear();
            }

        protected:
            // A one-shot's read: both sponges zeroed after it, the final
            // node's rate holding the output's first block (DESIGN 1484)
            secret_bytes _read_once(size_t n) noexcept {
                secret_bytes out = read(n);
                secure_zero_object(_final);
                secure_zero_object(_leaf);
                return out;
            }

            // A one-shot of X(a...) over data, made, read and zeroed in a
            // frame of its own below the caller (the squeeze keeps lanes of
            // the output in the frame it is inlined into), the stack under
            // it cleared after on the portable road (DESIGN 1484)
            template<class X, class... A>
            SGCL_NOINLINE static secret_bytes _once_frame(span<const byte> data, size_t n, const A&... a)
                noexcept(noexcept(X(a...))) {
                X x(a...);
                x.update(data);
                return x._read_once(n);
            }

            template<class X, class... A>
            SGCL_INLINE_HOT static secret_bytes _once(span<const byte> data, size_t n, const A&... a)
                noexcept(noexcept(X(a...))) {
                secret_bytes out = _once_frame<X>(data, n, a...);
                keccak_clear_stack();
                return out;
            }

        private:
            using Sponge = KeccakSponge<Rate, 12>;

            std::vector<byte> _custom;
            Sponge _final;           // the first chunk, then the chaining values
            Sponge _leaf;            // the chunk being absorbed past the first
            uint64_t _total = 0;     // the bytes of S so far
            uint64_t _leaves = 0;    // the chaining values in _final
            bool _reading = false;

            void _clear() noexcept {
                _final.init();
                _leaf.init();
                _total = 0;
                _leaves = 0;
                _reading = false;
            }

            void _cv_from(Sponge& leaf) noexcept {
                unsigned char cv[CvSize];
                leaf.pad(0x0b);
                leaf.squeeze(cv, CvSize);
                _final.absorb(cv, CvSize);
                ++_leaves;
                secure_zero(cv, sizeof cv);
            }

            // Two whole chunks at p into two chaining values, both leaves
            // through the permutation together
            void _two_leaves(const unsigned char* p) noexcept {
                constexpr size_t blocks = chunk_size / Rate, rest = chunk_size % Rate;
                uint64_t a[25] = {}, b[25] = {};
                keccak_absorb2<Rate, 12>(a, b, p, p + chunk_size, blocks);
                unsigned char la[Rate] = {}, lb[Rate] = {};
                sgcl::detail::copy_bytes(la, p + blocks * Rate, rest);
                sgcl::detail::copy_bytes(lb, p + chunk_size + blocks * Rate, rest);
                la[rest] = lb[rest] = 0x0b;
                la[Rate - 1] ^= 0x80;
                lb[Rate - 1] ^= 0x80;
                keccak_absorb2<Rate, 12>(a, b, la, lb, 1);
                unsigned char cv[2 * CvSize];
                for (size_t i = 0; i < CvSize; ++i) {
                    cv[i] = (unsigned char)(a[i / 8] >> (8 * (i % 8)));
                    cv[CvSize + i] = (unsigned char)(b[i / 8] >> (8 * (i % 8)));
                }
                _final.absorb(cv, 2 * CvSize);
                _leaves += 2;
                secure_zero(cv, sizeof cv);
                secure_zero(a, sizeof a);
                secure_zero(b, sizeof b);
            }

            void _absorb(const unsigned char* p, size_t n) noexcept {
                while (n != 0) {
                    if (_total < chunk_size) {
                        // the first chunk, into the final node
                        const size_t take = size_t(std::min<uint64_t>(n, chunk_size - _total));
                        _final.absorb(p, take);
                        _total += take;
                        p += take;
                        n -= take;
                        continue;
                    }
                    const size_t at = size_t(_total % chunk_size);
                    if (_total == chunk_size) {
                        // a second chunk begins: the first one closed by 0x03 and seven zeros
                        static constexpr unsigned char marker[8] = {0x03, 0, 0, 0, 0, 0, 0, 0};
                        _final.absorb(marker, 8);
                    } else if (at == 0) {
                        _cv_from(_leaf);   // the leaf before is whole
                        _leaf.init();
                    }
                    if (at == 0) {
                        // whole pairs of chunks straight from the input, the last chunk left
                        // to the leaf (whether it is the last is known later)
                        while (n > 2 * chunk_size) {
                            _two_leaves(p);
                            p += 2 * chunk_size;
                            n -= 2 * chunk_size;
                            _total += 2 * chunk_size;
                        }
                    }
                    const size_t take = std::min(n, chunk_size - at);
                    _leaf.absorb(p, take);
                    _total += take;
                    p += take;
                    n -= take;
                }
            }

            void _close() noexcept {
                _absorb(bytes(_custom.data()), _custom.size());
                unsigned char e[9];
                const size_t k = length_encode(_custom.size(), e);
                _absorb(e, k);
                if (_total <= chunk_size) {
                    _final.pad(0x07);
                    return;
                }
                _cv_from(_leaf);
                const size_t m = length_encode(_leaves, e);
                _final.absorb(e, m);
                static constexpr unsigned char end[2] = {0xff, 0xff};
                _final.absorb(end, 2);
                _final.pad(0x06);
            }

            // RFC 9861 §3.3: the bytes of x big-endian, no leading zero (none
            // for 0), followed by their count
            static size_t length_encode(uint64_t x, unsigned char* out) noexcept {
                size_t n = 0;
                while (n < 8 && (x >> (8 * n)) != 0) {
                    ++n;
                }
                for (size_t i = 0; i < n; ++i) {
                    out[i] = (unsigned char)(x >> (8 * (n - 1 - i)));
                }
                out[n] = (unsigned char)n;
                return n + 1;
            }
        };
    }

    class sha3_224 : public detail::Sha3<sha3_224, 28> {
    };

    class sha3_256 : public detail::Sha3<sha3_256, 32> {
    };

    class sha3_384 : public detail::Sha3<sha3_384, 48> {
    };

    class sha3_512 : public detail::Sha3<sha3_512, 64> {
    };

    // SHAKE128: 128 bits of security against every attack when at least 32
    // bytes are read (collisions need twice the output), Go's
    // sha3.NewShake128
    class shake128 : public detail::Shake<168> {
    public:
        // The first n bytes of the output over data, in one call
        SGCL_INLINE_HOT static secret_bytes of(span<const byte> data, size_t n) noexcept {
            return _once<shake128>(data, n);
        }
    };

    // SHAKE256: 256 bits of security when at least 64 bytes are read
    class shake256 : public detail::Shake<136> {
    public:
        SGCL_INLINE_HOT static secret_bytes of(span<const byte> data, size_t n) noexcept {
            return _once<shake256>(data, n);
        }
    };

    // cSHAKE128 (SP 800-185 §3): SHAKE128 under a customization string,
    // so that one input gives unrelated outputs in two uses; a function
    // name for the functions NIST defines on it (KMAC's "KMAC"). Both empty
    // is SHAKE128. Go's sha3.NewCSHAKE128(N, S), the arguments in the other
    // order: the customization is what a program gives
    class cshake128 : public detail::Cshake<168> {
    public:
        explicit cshake128(span<const byte> customization = {}, span<const byte> function_name = {}) noexcept
        : Cshake(customization, function_name) {
        }

        // The first n bytes of the output over data, in one call
        SGCL_API static secret_bytes of(span<const byte> data, size_t n, span<const byte> customization = {}) noexcept;
    };

    // cSHAKE256: the same on SHAKE256
    class cshake256 : public detail::Cshake<136> {
    public:
        explicit cshake256(span<const byte> customization = {}, span<const byte> function_name = {}) noexcept
        : Cshake(customization, function_name) {
        }

        SGCL_API static secret_bytes of(span<const byte> data, size_t n, span<const byte> customization = {}) noexcept;
    };

    // KMAC128 (SP 800-185 §4): a tag of any length under a key of any
    // length, on cSHAKE128; 32 bytes by default. A keyed hasher in the
    // shape of hmac: move-only (its states are the key's equivalent),
    // clone() for a copy, verify() in constant time
    class kmac128 : public detail::Kmac<kmac128, 168> {
    public:
        explicit kmac128(span<const byte> key, size_t tag_size = 32, span<const byte> customization = {})
        : Kmac(key, tag_size, customization) {
        }

        SGCL_INLINE_HOT kmac128 clone() const noexcept {
            return kmac128(*this, 0);
        }

        // The tag of data under key in one call, the data first
        SGCL_API static vector<byte> of(span<const byte> data, span<const byte> key, size_t tag_size = 32,
                               span<const byte> customization = {});

    private:
        SGCL_INLINE_HOT kmac128(const kmac128& other, int) noexcept
        : Kmac(other, 0) {
        }
    };

    // KMAC256: the same on cSHAKE256, 64 bytes by default
    class kmac256 : public detail::Kmac<kmac256, 136> {
    public:
        explicit kmac256(span<const byte> key, size_t tag_size = 64, span<const byte> customization = {})
        : Kmac(key, tag_size, customization) {
        }

        SGCL_INLINE_HOT kmac256 clone() const noexcept {
            return kmac256(*this, 0);
        }

        SGCL_API static vector<byte> of(span<const byte> data, span<const byte> key, size_t tag_size = 64,
                               span<const byte> customization = {});

    private:
        SGCL_INLINE_HOT kmac256(const kmac256& other, int) noexcept
        : Kmac(other, 0) {
        }
    };

    namespace detail {
        SGCL_INLINE_HOT unsigned char turboshake_domain(uint8_t domain) {
            if (domain < 0x01 || domain > 0x7f) {
                throw invalid_argument("sgcl::crypto::turboshake: a domain byte outside 0x01..0x7f");
            }
            return domain;
        }
    }

    // TurboSHAKE128 (RFC 9861 §2): SHAKE128 on 12 rounds of Keccak, about
    // twice as fast, with a domain byte of 0x01..0x7F that separates its
    // uses (0x1F by default)
    class turboshake128 : public detail::Shake<168, 12> {
    public:
        explicit turboshake128(uint8_t domain = 0x1f) {
            _domain = detail::turboshake_domain(domain);
        }

        // As new: the input open again, the domain kept
        SGCL_INLINE_HOT void reset() noexcept {
            _state.init();
            _reading = false;
        }

        SGCL_API static secret_bytes of(span<const byte> data, size_t n, uint8_t domain = 0x1f);
    };

    // TurboSHAKE256: the same at the rate of SHAKE256
    class turboshake256 : public detail::Shake<136, 12> {
    public:
        explicit turboshake256(uint8_t domain = 0x1f) {
            _domain = detail::turboshake_domain(domain);
        }

        SGCL_INLINE_HOT void reset() noexcept {
            _state.init();
            _reading = false;
        }

        SGCL_API static secret_bytes of(span<const byte> data, size_t n, uint8_t domain = 0x1f);
    };

    // KT128, KangarooTwelve (RFC 9861 §3): a hash of any output length on
    // TurboSHAKE128 whose chunks of 8192 bytes are hashed apart, two at a
    // time on arm64; a customization string separates uses
    class kt128 : public detail::Kangaroo<168, 32> {
    public:
        explicit kt128(span<const byte> customization = {})
        : Kangaroo(customization) {
        }

        SGCL_API static secret_bytes of(span<const byte> data, size_t n, span<const byte> customization = {});
    };

    // KT256: the same on TurboSHAKE256, chaining values of 64 bytes
    class kt256 : public detail::Kangaroo<136, 64> {
    public:
        explicit kt256(span<const byte> customization = {})
        : Kangaroo(customization) {
        }

        SGCL_API static secret_bytes of(span<const byte> data, size_t n, span<const byte> customization = {});
    };

    namespace detail {
        template<>
        inline constexpr bool crypto_digest<sha3_224> = true;

        template<>
        inline constexpr bool crypto_digest<sha3_256> = true;

        template<>
        inline constexpr bool crypto_digest<sha3_384> = true;

        template<>
        inline constexpr bool crypto_digest<sha3_512> = true;
    }
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::crypto::sha3_224) == 208);
    static_assert(alignof(sgcl::crypto::sha3_224) == 8);
    static_assert(sizeof(sgcl::crypto::sha3_256) == 208);
    static_assert(alignof(sgcl::crypto::sha3_256) == 8);
    static_assert(sizeof(sgcl::crypto::sha3_384) == 208);
    static_assert(alignof(sgcl::crypto::sha3_384) == 8);
    static_assert(sizeof(sgcl::crypto::sha3_512) == 208);
    static_assert(alignof(sgcl::crypto::sha3_512) == 8);
    static_assert(sizeof(sgcl::crypto::shake128) == 216);
    static_assert(alignof(sgcl::crypto::shake128) == 8);
    static_assert(sizeof(sgcl::crypto::shake256) == 216);
    static_assert(alignof(sgcl::crypto::shake256) == 8);
    static_assert(sizeof(sgcl::crypto::cshake128) == 424);
    static_assert(alignof(sgcl::crypto::cshake128) == 8);
    static_assert(sizeof(sgcl::crypto::cshake256) == 424);
    static_assert(alignof(sgcl::crypto::cshake256) == 8);
    static_assert(sizeof(sgcl::crypto::kmac128) == 424);
    static_assert(alignof(sgcl::crypto::kmac128) == 8);
    static_assert(sizeof(sgcl::crypto::kmac256) == 424);
    static_assert(alignof(sgcl::crypto::kmac256) == 8);
    static_assert(sizeof(sgcl::crypto::turboshake128) == 216);
    static_assert(alignof(sgcl::crypto::turboshake128) == 8);
    static_assert(sizeof(sgcl::crypto::turboshake256) == 216);
    static_assert(alignof(sgcl::crypto::turboshake256) == 8);
    static_assert(sizeof(sgcl::crypto::kt128) == 464);
    static_assert(alignof(sgcl::crypto::kt128) == 8);
    static_assert(sizeof(sgcl::crypto::kt256) == 464);
    static_assert(alignof(sgcl::crypto::kt256) == 8);
}
#endif
// ABI layout end
