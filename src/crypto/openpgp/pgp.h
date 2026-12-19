//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The library's own parts of OpenPGP (sgcl/crypto/openpgp.h), written from
// RFC 9580: the packet framing (§4), the algorithms' ids (§9), key material
// (§5.5), signatures and their hashing (§5.2), S2K (§3.7), armor (§6), and
// the states of the public handles.
#pragma once

#include <sgcl/crypto/openpgp.h>

#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/api.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/crypto/error.h>
#include <sgcl/crypto/rsa.h>
#include <sgcl/crypto/secret.h>
#include <sgcl/crypto/sha1.h>
#include <sgcl/crypto/sha256.h>
#include <sgcl/crypto/sha3.h>
#include <sgcl/crypto/sha512.h>
#include <src/crypto/detail/key_gate.h>

#include <array>
#include <bit>
#include <cstdint>
#include <cstring>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace sgcl::inline v1::crypto::openpgp::detail {
    using U8 = uint8_t;
    using Bytes = std::vector<U8>;
    // Whether two strings of bytes are the same bytes (a kept one and a
    // working one)
    inline bool same_bytes(span<const U8> a, span<const U8> b) noexcept {
        return a.size() == b.size() && (a.empty() || std::memcmp(a.data(), b.data(), a.size()) == 0);
    }

    // The bytes a certificate's state keeps (its keys' material, its
    // packets): managed, as the state that holds them, so that a
    // certificate let go of is counted by the collector's trigger until its
    // sweep (RULES 3.2, pitfall 34; DESIGN 920). Working buffers stay Bytes
    using KeptBytes = vector<U8>;

    // --- ids (RFC 9580 §9) ----------------------------------------------------

    namespace tag {
        inline constexpr U8 pkesk = 1, signature = 2, skesk = 3, one_pass = 4, secret_key = 5, public_key = 6, secret_subkey = 7,
                            compressed = 8, sed = 9, marker = 10, literal = 11, trust = 12, user_id = 13, public_subkey = 14,
                            user_attribute = 17, seipd = 18, mdc = 19, padding = 21;
    }

    namespace algo {
        inline constexpr U8 rsa = 1, rsa_e = 2, rsa_s = 3, elgamal = 16, dsa = 17, ecdh = 18, ecdsa = 19, eddsa_legacy = 22,
                            x25519 = 25, x448 = 26, ed25519 = 27, ed448 = 28;
    }

    namespace hash {
        inline constexpr U8 md5 = 1, sha1 = 2, ripemd160 = 3, sha256 = 8, sha384 = 9, sha512 = 10, sha224 = 11, sha3_256 = 12, sha3_512 = 14;
    }

    namespace cipher {
        inline constexpr U8 aes128 = 7, aes192 = 8, aes256 = 9;
    }

    namespace aead {
        inline constexpr U8 eax = 1, ocb = 2, gcm = 3;
    }

    namespace sigtype {
        inline constexpr U8 binary = 0x00, text = 0x01, standalone = 0x02, generic_cert = 0x10, persona_cert = 0x11, casual_cert = 0x12,
                            positive_cert = 0x13, subkey_binding = 0x18, primary_binding = 0x19, direct_key = 0x1f, key_revocation = 0x20,
                            subkey_revocation = 0x28, cert_revocation = 0x30, timestamp = 0x40, third_party = 0x50;
    }

    namespace sub {
        inline constexpr U8 created = 2, sig_expires = 3, exportable = 4, trust = 5, regex = 6, revocable = 7, key_expires = 9,
                            pref_symmetric = 11, revocation_key = 12, issuer_id = 16, notation = 20, pref_hash = 21, pref_compression = 22,
                            server_prefs = 23, pref_server = 24, primary_uid = 25, policy = 26, key_flags = 27, signer_uid = 28,
                            revocation_reason = 29, features = 30, target = 31, embedded = 32, issuer_fp = 33, recipient_fp = 35,
                            pref_aead = 39;
    }

    namespace flag {
        inline constexpr U8 certify = 0x01, sign = 0x02, encrypt_comms = 0x04, encrypt_storage = 0x08, split = 0x10, authenticate = 0x20,
                            group = 0x80;
    }

    // The sizes of the native keys and signatures (§5.5.5.7 to 10)
    size_t native_public_size(U8 a) noexcept;
    size_t native_secret_size(U8 a) noexcept;

    // The digest size of a hash id; 0 for one not used here
    size_t digest_size_of(U8 h) noexcept;

    // A v6 signature's salt size for its hash (§5.2.3: 16 for SHA-256 and
    // SHA3-256 and SHA-224, 24 for SHA-384, 32 for SHA-512 and SHA3-512)
    size_t salt_size_of(U8 h) noexcept;

    // The key size of a cipher; 0 for one not used here
    size_t key_size_of(U8 c) noexcept;

    // The nonce size of an AEAD mode (§5.13.2: EAX 16, OCB 15, GCM 12)
    size_t nonce_size_of(U8 m) noexcept;

    // --- bytes ---------------------------------------------------------------------

    // Plain memory zeroed when it goes, and every block a growth or a cut
    // leaves zeroed too: secrets and plaintexts are crypto::secret_bytes
    // (module review D2: the module's own type zeroed its size, not its
    // room). Read as U8 here; appended to through its storage, which grows
    // by doubling (secret_bytes' own resize takes a block of exactly n)
    SGCL_INLINE_HOT U8* ptr(secret_bytes& s) noexcept {
        return reinterpret_cast<U8*>(s.as_span().data());
    }

    SGCL_INLINE_HOT const U8* ptr(const secret_bytes& s) noexcept {
        return reinterpret_cast<const U8*>(s.as_span().data());
    }

    // n bytes at p (not inside s) appended. A growth takes a block twice as
    // large (at least `first`, at most `most` unless more is needed, at
    // least what is needed), the old one zeroed (pitfall 13: a doubling
    // capped at what the data may come to)
    SGCL_INLINE_HOT void append(secret_bytes& s, const U8* p, size_t n, size_t first = 0, size_t most = SIZE_MAX) {
        auto& v = crypto::detail::SecretAccess::storage(s);
        if (n > v.capacity() - v.size()) {
            const size_t need = v.size() + n;
            size_t room = v.capacity() > SIZE_MAX / 2 ? SIZE_MAX : 2 * v.capacity();
            room = room < first ? first : room;
            room = room > most ? most : room;
            room = room < need ? need : room;
            v.reserve(room);
        }
        v.append(reinterpret_cast<const byte*>(p), n);
    }

    SGCL_INLINE_HOT void push(secret_bytes& s, U8 b) {
        const byte x{b};
        crypto::detail::SecretAccess::storage(s).push_back(x);
    }

    // n bytes, the first size() kept, the rest zero: past the room a block
    // of the larger of twice it and n, the old one zeroed (a resize of
    // secret_bytes takes exactly n: a loop of them would copy quadratically)
    SGCL_INLINE_HOT void grow(secret_bytes& s, size_t n) {
        auto& v = crypto::detail::SecretAccess::storage(s);
        if (n > v.capacity()) {
            v.reserve(n > SIZE_MAX / 2 || n > 2 * v.capacity() ? n : 2 * v.capacity());
        }
        v.resize(n);
    }

    // Room for n bytes: a block of exactly n past the room
    SGCL_INLINE_HOT void reserve(secret_bytes& s, size_t n) {
        crypto::detail::SecretAccess::storage(s).reserve(n);
    }

    struct Writer {
        Bytes& out;

        void put(U8 b) {
            out.push_back(b);
        }

        void put16(uint32_t v) {
            out.push_back(U8(v >> 8));
            out.push_back(U8(v));
        }

        void put32(uint32_t v) {
            for (int i = 3; i >= 0; --i) {
                out.push_back(U8(v >> (8 * i)));
            }
        }

        void put64(uint64_t v) {
            for (int i = 7; i >= 0; --i) {
                out.push_back(U8(v >> (8 * i)));
            }
        }

        void put(const U8* p, size_t n) {
            out.insert(out.end(), p, p + n);
        }

        void put(span<const U8> b) {
            out.insert(out.end(), b.begin(), b.end());
        }

        void put(std::string_view s) {
            out.insert(out.end(), s.begin(), s.end());
        }

        // An MPI (§3.2): the bit count, then the bytes without leading zeros
        void mpi(const U8* p, size_t n);
    };

    // A cursor over bytes: every read checked against what is left, a
    // failed read leaves ok false and reads nothing more
    struct Reader {
        const U8* p = nullptr;
        size_t n = 0;
        size_t at = 0;
        bool ok = true;

        Reader() = default;
        Reader(const U8* data, size_t size) : p(data), n(size) {}

        size_t left() const noexcept {
            return ok ? n - at : 0;
        }

        bool empty() const noexcept {
            return left() == 0;
        }

        bool need(size_t k) noexcept {
            if (!ok || n - at < k) {
                ok = false;
                return false;
            }
            return true;
        }

        U8 get() noexcept {
            return need(1) ? p[at++] : 0;
        }

        uint32_t get16() noexcept {
            if (!need(2)) {
                return 0;
            }
            uint32_t v = uint32_t(p[at]) << 8 | p[at + 1];
            at += 2;
            return v;
        }

        uint32_t get32() noexcept {
            if (!need(4)) {
                return 0;
            }
            uint32_t v = uint32_t(p[at]) << 24 | uint32_t(p[at + 1]) << 16 | uint32_t(p[at + 2]) << 8 | p[at + 3];
            at += 4;
            return v;
        }

        const U8* take(size_t k) noexcept {
            if (!need(k)) {
                return nullptr;
            }
            const U8* r = p + at;
            at += k;
            return r;
        }

        // An MPI's bytes (§3.2): the bits above its count in the first
        // byte zero; strict (v6 keys, signatures and PKESKs): the count
        // exactly the bit length of its value, no zero byte in front
        bool mpi(const U8*& data, size_t& size, bool strict = false) noexcept;
    };

    // --- packets (§4.2) ------------------------------------------------------------

    struct Packet {
        U8 tag = 0;
        bool legacy = false;           // read with a legacy header
        const U8* body = nullptr;      // the body where it lies, or joined's
        size_t size = 0;
        size_t offset = 0;             // of its header in the input
        std::unique_ptr<secret_bytes> joined;   // the parts of a partial-length body, joined (plain memory of one owner)
    };

    // The packets of data, in order; errc::malformed for a header or a
    // length the data cannot hold, a partial length on a packet that may
    // not have one or a first part under 512 bytes. At most max packets
    expected<std::vector<Packet>, error> packets_of(const U8* data, size_t size, size_t max = 1u << 20);

    // The most a definite length says (§4.2.1.3: a five-octet length, a
    // 4-octet scalar): a packet that cannot be partial is never longer
    inline constexpr size_t max_definite = 0xffffffff;

    // A packet's header in the OpenPGP format, for a body of n bytes, n at
    // most max_definite (std::length_error past it: a packet of a type that
    // cannot be partial is refused before, where it is made or read)
    void header(Bytes& out, U8 tag, size_t n);

    // The same header into out (at most 6 bytes): its length
    size_t header_to(U8 out[6], U8 tag, size_t n);

    // The length of that header (§4.2.1) for a body of n bytes
    constexpr size_t header_size(size_t n) noexcept {
        return n < 192 ? 2 : n < 8384 ? 3 : 6;
    }

    // A whole packet (header() and the body; a data packet: data_packet)
    void packet(Bytes& out, U8 tag, const Bytes& body);

    // The data packets (§4.2.1.4: literal, compressed, encrypted) are the
    // only ones that may take partial lengths. One whose body is longer
    // than partial_above() bytes is written in partial lengths: parts of
    // the largest power of two not above it (at most 2^30, the largest
    // part §4.2.1.4 has; at least 512, its least first part) while more
    // than partial_above() is left, the rest under a definite length; a
    // shorter one under one definite length, as before. partial_above() is
    // max_definite: a body that a five-octet length can say keeps it, one
    // past 2^32 - 1 bytes is never written with its length cut (DESIGN
    // 1035). Set lower by a test alone (set_partial_above, clamped to 512 ..
    // max_definite), to read the partial form back at a small size
    SGCL_API size_t partial_above() noexcept;
    SGCL_API void set_partial_above(size_t n) noexcept;

    bool may_be_partial(U8 tag) noexcept;

    // The bytes a data packet of a body of n bytes takes, its headers
    // included, when written with partial lengths past `above`
    size_t data_packet_size(size_t n, size_t above) noexcept;

    // A data packet of a body of n bytes: its headers written through
    // put(const U8*, size_t), its bytes from..from + k through
    // body(from, k), in parts as data_packet_size counts them (the body's
    // bytes copied where they lie: no copy of them here)
    template<class Put, class Body>
    void data_packet_to(Put&& put, Body&& body, U8 tag, size_t n, size_t above) {
        U8 h[6];
        if (n <= above) {
            put(h, header_to(h, tag, n));
            body(size_t(0), n);
            return;
        }
        const size_t part = std::bit_floor(above < (size_t(1) << 30) ? above : size_t(1) << 30);
        const U8 code = U8(224 + std::countr_zero(part));
        h[0] = U8(0xc0 | tag);
        put(h, 1);
        size_t at = 0;
        while (n - at > above) {   // above >= part: a partial part is never the last one
            put(&code, 1);
            body(at, part);
            at += part;
        }
        const size_t k = header_to(h, tag, n - at);
        put(h + 1, k - 1);   // the last part's definite length (the tag went first)
        body(at, n - at);
    }

    // A data packet appended to out
    void data_packet(Bytes& out, U8 tag, const U8* body, size_t n);

    // The message to `to` (binary, SEIPD v2) whose encrypted data is
    // `packets` as they are: for the tests of what sgcl itself never
    // writes (compressed data, other grammars)
    SGCL_API expected<vector<byte>, error> encrypt_packets(const U8* packets, size_t n, const vector<certificate>& to);

    // --- armor (§6) ------------------------------------------------------------------

    // The bytes of armored text (the first block: its label in label), or
    // the data as it is when it is not armored
    expected<secret_bytes, error> dearmor(const U8* data, size_t size, std::string* label = nullptr);

    // Whether the data starts (after white space) with an armor line
    bool armored(const U8* data, size_t size) noexcept;

    // The data armored under label (§6.2: BEGIN line, a blank line, base64
    // in lines of 64, END line; no CRC)
    std::string armor(std::string_view label, const U8* data, size_t size);

    // The length of that armor, and the armor written into out (that many
    // bytes): the base64 encoded once into out's tail, then each line of 64
    // moved forward to its place; nothing of the data copied outside out
    // (a secret key's armor is written into a secret_bytes this way)
    size_t armored_size(std::string_view label, size_t size) noexcept;
    void armor_to(char* out, std::string_view label, const U8* data, size_t size);

    // --- hashing ---------------------------------------------------------------------

    // A hash chosen at run time. Its state lies in the object (no block of
    // its own) and is zeroed by the destructor: it holds what was hashed
    // last (the chaining value and the tail not yet compressed), which is a
    // password in an S2K, an ECDH shared secret in a KEK, secret-key
    // material in its check, a plaintext in its signature (module review
    // C1: the state was a block freed unzeroed)
    class Hasher {
    public:
        explicit Hasher(U8 id) noexcept;
        ~Hasher();
        Hasher(const Hasher& o) noexcept;   // the state so far: one prefix hashed once, finished many times
        Hasher& operator=(const Hasher&) = delete;

        bool valid() const noexcept {
            return _id != 0;
        }

        void update(const U8* p, size_t n);

        void update(span<const U8> b) {
            update(b.data(), b.size());
        }

        // the digest into out (digest_size_of(id) bytes)
        void finish(U8* out);

    private:
        using Any = std::variant<crypto::sha1, crypto::sha224, crypto::sha256, crypto::sha384, crypto::sha512, crypto::sha3_256,
                                 crypto::sha3_512>;

        // begun and ended by hand: alive while _id is not 0
        union State {
            State() noexcept {}
            ~State() {}
            Any h;
        };

        State _s;
        U8 _id;
    };

    // The bytes this thread's OpenPGP hashers took (a counter of work, for
    // the tests of the call budgets)
    SGCL_API uint64_t& hashed_bytes() noexcept;

    // The public-key operations (verify_digest) this thread ran (a counter
    // of work, for the tests of the call budgets)
    SGCL_API uint64_t& public_key_checks() noexcept;

    // What one call may spend on input from outside (DESIGN 548 (c)),
    // counted before it is spent: the bytes signature checks hash, Argon2's
    // bytes x passes and the bytes iterated S2Ks hash, over every key,
    // signature and session key packet of the call. The S2Ks derived, by
    // specifier and key size: one derivation per distinct specifier (the
    // password is the call's), found again in O(log n)
    struct Budget {
        uint64_t hashing = 0;
        uint64_t argon2 = 0;
        uint64_t iterated = 0;
        bool hashing_spent = false;          // a check refused for the budget
        std::map<Bytes, secret_bytes> derived;     // by key size || specifier: a tree, its keys from input (pitfall 23)

        Budget(uint64_t hashing_bytes, const limits& l) noexcept
        : hashing(hashing_bytes)
        , argon2(l.max_argon2_total)
        , iterated(l.max_s2k_hashing) {
        }

        bool take_hashing(uint64_t n) noexcept {
            if (n > hashing) {
                hashing_spent = true;
                return false;
            }
            hashing -= n;
            return true;
        }
    };

    // The hashing budget of a call over input of n bytes: 16 times it and 1 MiB
    inline uint64_t hashing_budget(uint64_t n) noexcept {
        return 16 * n + (uint64_t(1) << 20);
    }

    // --- key material (§5.5.2, §5.5.5) ---------------------------------------------

    // The curves of v4 keys
    enum class Curve : U8 { none, p256, p384, p521, ed25519_legacy, curve25519_legacy };

    // A key's fingerprint in place: 32 bytes (v6) or 20 (v4), no block of
    // its own (DESIGN 920)
    struct Fingerprint {
        std::array<U8, 32> bytes{};
        U8 length = 0;

        const U8* data() const noexcept {
            return bytes.data();
        }
        U8* data() noexcept {
            return bytes.data();
        }
        size_t size() const noexcept {
            return length;
        }
        bool empty() const noexcept {
            return length == 0;
        }
        const U8* begin() const noexcept {
            return bytes.data();
        }
        const U8* end() const noexcept {
            return bytes.data() + length;
        }
        void resize(size_t n) noexcept {
            length = U8(n);
        }
        operator span<const U8>() const noexcept {
            return span<const U8>(bytes.data(), length);
        }
    };

    // A run of a key's body: where its material lies, read through the body
    struct BodyPiece {
        uint32_t at = 0;
        uint32_t size = 0;

        span<const U8> of(const KeptBytes& body) const noexcept {
            return span<const U8>(body.data() + at, size);
        }
    };

    struct PublicKey {
        U8 version = 0;
        uint32_t created = 0;
        U8 algorithm = 0;
        KeptBytes body;                // the packet body as read or written: what fingerprints and signatures hash
        Fingerprint fingerprint;       // 32 (v6) or 20 (v4) bytes
        // the material, pieces of the body (DESIGN 920: one block a key)
        BodyPiece oid_at;              // 18, 19, 22: the curve's OID
        BodyPiece native_at;           // 25 to 28: the key; 22 and 18 on Curve25519: the 32 bytes after 0x40; 19, 18 NIST: the point
        Curve curve = Curve::none;
        BodyPiece n_at, e_at;          // RSA
        U8 kdf_hash = 0, kdf_cipher = 0;   // ECDH
        size_t material_end = 0;       // the body's length (the secret part of a secret key packet follows it)

        span<const U8> oid() const noexcept {
            return oid_at.of(body);
        }
        span<const U8> native() const noexcept {
            return native_at.of(body);
        }
        span<const U8> n() const noexcept {
            return n_at.of(body);
        }
        span<const U8> e() const noexcept {
            return e_at.of(body);
        }

        // The key id: the fingerprint's first 8 bytes (v6) or last 8 (v4)
        std::array<U8, 8> key_id() const noexcept;

        bool can_sign() const noexcept;
        bool can_encrypt() const noexcept;
    };

    // The public key of a key packet's body (public or secret; the end of
    // the public part in material_end). Unsupported versions and
    // algorithms are errc::unsupported with what they are
    expected<PublicKey, error> public_key_of(const U8* body, size_t size);

    // The hash input of a key (§5.2.4): 0x9B and 4 bytes of length (v6), or
    // 0x99 and 2 (v4), then the body
    void hash_key(Hasher& h, const PublicKey& k);

    // --- signatures (§5.2) --------------------------------------------------------

    struct Signature {
        U8 version = 0, type = 0, algorithm = 0, hash = 0;
        Bytes hashed;                  // version through the hashed subpackets: the trailer's part
        Bytes salt;                    // v6
        U8 left16[2] = {};
        Bytes material;                // native: the bytes; RSA: s; ECDSA and EdDSALegacy: r and s, each padded to the curve's size
        Bytes r, s;                    // MPIs of ECDSA/EdDSALegacy, as read
        Bytes raw;                     // the whole packet body

        // subpackets
        uint32_t created = 0;
        bool has_created = false;
        uint32_t expires = 0;          // seconds after created; 0: never
        uint32_t key_expires = 0;      // seconds after the key's creation; 0: never
        bool has_key_expires = false;
        U8 key_flags = 0;
        bool has_key_flags = false;
        bool primary_uid = false;
        U8 features = 0;
        Bytes issuer_fp;               // with its version byte stripped
        std::array<U8, 8> issuer_id{};
        bool has_issuer_id = false;
        Bytes embedded;                // an embedded signature's body (a primary key binding)
        U8 revocation_code = 0;        // the Reason for Revocation's code (§5.2.3.31)
        bool has_revocation_reason = false;
        bool unknown_critical = false;
        bool hashed_issuer = false;
        bool malformed = false;        // §5.2.5: an issuer fingerprint of another version, an issuer key ID not its low 64 bits
    };

    expected<Signature, error> signature_of(const U8* body, size_t size);

    // The hashed part of a v6 or v4 signature's trailer, appended after the
    // data (§5.2.4)
    void hash_trailer(Hasher& h, const Signature& s);

    // Whether the digest is the signature's under the key (the signature's
    // algorithm the key's, its hash long enough: §5.2.3.3)
    bool verify_digest(const PublicKey& k, const Signature& s, const U8* digest, size_t n);

    // --- ciphers (pgp_crypto.cpp) ----------------------------------------------------

    // The AEAD modes of §5.13 over AES (the nonce of the mode's size, the
    // tag of 16 bytes after the ciphertext); false for an unknown cipher or
    // mode, or (open) a tag that does not match, out then zeroed
    SGCL_API bool aead_seal(U8 cipher_algo, U8 mode, const U8* key, const U8* nonce, const U8* ad, size_t adn, const U8* in, size_t n, U8* out);
    SGCL_API bool aead_open(U8 cipher_algo, U8 mode, const U8* key, const U8* nonce, const U8* ad, size_t adn, const U8* in, size_t n, U8* out);

    // CFB of AES with an IV of 16 bytes (§5.7, no resynchronization)
    void cfb_decrypt(U8 cipher_algo, const U8* key, const U8* iv, const U8* in, size_t n, U8* out);

    // The key of an S2K specifier (§3.7: iterated and salted, Argon2; the
    // simple ones refused) for a password. v6: the specifier is a v6
    // packet's, where SHA-1 is refused (§9.5)
    expected<secret_bytes, error> s2k_key(const U8* spec, size_t n, span<const byte> password, size_t key_size, const limits& l, Budget& b,
                                    bool v6 = true);

    // A new Argon2 specifier: a random salt, t 3, p 4, 64 MiB
    Bytes s2k_argon2_spec();

    // --- subpackets written --------------------------------------------------------

    void subpacket(Bytes& out, U8 type, const U8* data, size_t n, bool critical = false);

    // --- the states of the handles -------------------------------------------------

    // A revocation (§5.2.3.31): soft when the key was superseded or
    // retired, so that its signatures made before stay valid; hard
    // otherwise (compromised, no reason given)
    struct Revocation {
        bool revoked = false;
        bool soft = false;
        uint32_t at = 0;               // the revocation's creation time

        void add(const Signature& s) noexcept;

        // Whether a signature made at t by the key stands despite it
        bool spares(uint32_t t) const noexcept {
            return !revoked || (soft && t < at);
        }
    };

    struct Component {
        PublicKey key;
        vector<KeptBytes> sigs;        // its binding (and revocation) signatures, packets
        U8 flags = 0;
        uint32_t expires = 0;          // seconds after creation; 0: never
        Revocation revoked;
    };

    struct UserId {
        string id;                     // the packet's body (its header made when written out)
        vector<KeptBytes> sigs;
        bool primary = false;
        uint32_t created = 0;          // the self-signature's
    };

    // A certificate's data, in managed memory to its last byte (DESIGN 920)
    struct CertData {
        Component primary;
        vector<KeptBytes> direct;      // direct key signatures and revocations, packets
        vector<UserId> uids;
        vector<Component> subkeys;
        vector<string> problems;
        Revocation revoked;
        bool unusable = false;         // a v6 key without a valid direct key signature (§5.2.3.10)
    };

    // The secret part of a key
    struct SecretPart {
        secret_bytes material;               // native (25-28), or the MPI's value for keys of one MPI (ECDH: the scalar, big-endian as written)
        std::unique_ptr<const crypto::rsa::private_key> rsa;   // RSA (1, 2): the key, checked whole when read; plain memory of one owner, cloned with the part
        secret_bytes rejection;              // RSA: the key of its implicit rejection (pgp_rsa.cpp), from d
        bool present = false;          // false: a key without its secret (a stub), or of an algorithm only its public part is used of

        SecretPart() = default;
        SecretPart(SecretPart&&) noexcept = default;
        SecretPart& operator=(SecretPart&&) noexcept = default;

        // A copy (secret_key::clone) copies the secrets, the RSA key's words too
        SecretPart(const SecretPart& o)
        : material(o.material.clone())
        , rsa(o.rsa ? std::make_unique<const crypto::rsa::private_key>(o.rsa->clone()) : nullptr)
        , rejection(o.rejection.clone())
        , present(o.present) {
        }

        SecretPart& operator=(const SecretPart& o) {
            if (this != &o) {
                SecretPart copy(o);
                *this = std::move(copy);
            }
            return *this;
        }
    };

    // --- RSA (pgp_rsa.cpp) ---------------------------------------------------------

    // The RSA key of an OpenPGP key's public part and its secret MPIs d, p,
    // q, u (§5.5.5.1: p < q, u = p^-1 mod q), checked whole; nullptr when
    // the numbers do not agree
    std::unique_ptr<const crypto::rsa::private_key> rsa_key_of(const PublicKey& k, const U8* d, size_t dn, const U8* p, size_t pn, const U8* q,
                                                               size_t qn, const U8* u, size_t un, secret_bytes& rejection);

    // The session key message of an RSA PKESK (§5.1.3): m^e mod n
    // decrypted, its EME-PKCS1-v1_5 encoding (§12.1.2) read in constant
    // time, and the message checked as a v3 PKESK's (key_size 0: the
    // cipher, the key and its checksum) or a v6 one's (the key of
    // key_size bytes and its checksum). A ciphertext whose encoding or
    // message is not one gives a message of the same form drawn from the
    // key's rejection key and the ciphertext (implicit rejection), so that
    // every failure shows as the encrypted data that does not open, in the
    // same time (§13.5). out holds 35 bytes; its length into n
    void rsa_session(const SecretPart& sp, const U8* c, size_t cn, size_t key_size, U8* out, size_t& n);
}

namespace sgcl::inline v1::crypto::openpgp::detail {
    // A secret key's data: its certificate and the secrets of its keys
    struct KeyData {
        CertData d;
        SecretPart primary;   // plain: the primary key's secrets, in storage its holder zeroes (RULES 3.17) (DESIGN 886)
        // plain: the subkeys' secrets, one a subkey of the certificate, in storage their holder zeroes (RULES 3.17) (DESIGN 886)
        std::vector<SecretPart> subkeys;   // the CertData's subkeys', in their order
    };
}

namespace sgcl::inline v1::crypto::openpgp {
    struct certificate::State {
        detail::CertData d;
    };

    // The secrets read under a use of gate; close() zeroes them (DESIGN 1001)
    struct secret_key::State : detail::KeyData {
        mutable crypto::detail::KeyGate gate;

        // The secret parts destroyed, each zeroing its bytes: by close() or
        // the last use after it, when no use reads them (pgp_keys.cpp)
        void wipe() const noexcept;
    };

    namespace detail {
        struct OpenPgpAccess {
            static const CertData& data(const certificate& c) noexcept {
                return c._s->d;
            }

            static const KeyData& state(const secret_key& k) noexcept {
                return *sgcl::detail::nonnull(k._s);
            }

            // The state with its gate: a use of one key, of several
            using Use = crypto::detail::KeyUse<const secret_key::State>;
            using Uses = crypto::detail::KeyUses<const secret_key::State>;

            static const secret_key::State& full(const secret_key& k) noexcept {
                return *sgcl::detail::nonnull(k._s);
            }

            // Every key in use for the call: false when one of them is closed
            static bool use_all(Uses& u, const vector<secret_key>& keys) {
                u.reserve(keys.size());
                for (const auto& k : keys) {
                    if (!u.add(*sgcl::detail::nonnull(k._s))) {
                        return false;
                    }
                }
                return true;
            }

            static certificate make(CertData d);

            static secret_key make_secret(KeyData k);
        };

        // The certificate of packets: the primary key packet first (public
        // or secret), its signatures checked (bindings that do not verify
        // dropped, named in problems); the secrets of a secret key packet
        // through out (nullptr: read as public)
        expected<CertData, error> read_cert(const std::vector<Packet>& ps, size_t& i, KeyData* out, Budget& b, span<const byte> passphrase,
                                            const limits& l);

        // The certificate's packets written out
        Bytes cert_bytes(const CertData& d);

        // The time now, in seconds since 1970
        uint32_t now_s() noexcept;

        // Whether a key of the certificate (primary or a subkey) is alive at t
        bool alive(const CertData& d, const Component& c, uint32_t t) noexcept;

        using Feed = std::function<void(Hasher&)>;

        // Whether s is k's signature over what feed hashes (the salt and the
        // trailer around it): the versions agree, the salt is its hash's
        // size, no critical subpacket unknown, the creation time there
        bool check(const PublicKey& k, const Signature& s, const Feed& feed);

        // check, its hashing (cost bytes, the feed's) taken from b first;
        // false, b.hashing_spent set, when b cannot pay it
        bool check(const PublicKey& k, const Signature& s, const Feed& feed, uint64_t cost, Budget& b);

        // Whether the digest (salt, data and trailer hashed) is s's under
        // k: check's rules, the hashing done by the caller
        bool check_digest(const PublicKey& k, const Signature& s, const U8* digest);

        // A v6 signature's packet body by signer over what feed hashes,
        // SHA-512, the hashed subpackets given and the unhashed ones
        Bytes sign_v6(const PublicKey& signer, const secret_bytes& secret, U8 type, const Bytes& hashed_subs, const Bytes& unhashed_subs, const Feed& feed,
                      const Bytes* salt = nullptr);

        // The hashed subpackets every signature made here starts with: the
        // creation time and the issuer's fingerprint
        Bytes base_subpackets(const PublicKey& signer, uint32_t created);

        // The user ID's hash input (§5.2.4: 0xB4, 4 bytes of length)
        void hash_uid(Hasher& h, std::string_view uid);
    }
}
