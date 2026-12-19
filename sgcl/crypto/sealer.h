//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/crypto/error.h>
#include <sgcl/crypto/secret.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/io/error.h>
#include <sgcl/io/reader.h>
#include <sgcl/io/writer.h>
#include <sgcl/time/datetime.h>

#include <cstddef>
#include <cstdint>

// A set of keys for a program's own data (Google Tink's keysets, Rails'
// MessageEncryptor and MessageVerifier, Django's signing): one primary key
// that seals, earlier keys that still open, each with an id the sealed data
// carries, so that a key can be rotated without breaking what it sealed.
//
// - seal/open: XChaCha20-Poly1305 with a random nonce of 192 bits (no nonce
//   state, safe for any number of messages per key), the purpose bound as
//   additional data: a cookie sealed for "session" does not open as a
//   "reset-link";
// - tokens for URLs and cookies, base64url without padding: signed
//   (sign_token: HMAC-SHA256, the payload readable in the token) or sealed
//   (seal_token: the payload encrypted), each with its purpose and an
//   expiry;
// - envelope encryption of large data (seal_stream): a fresh data key per
//   object, wrapped by the primary key, and the data in chunks of 64 KiB
//   sealed as age's STREAM; rewrap() moves an object to a new primary by
//   its header alone, the data untouched.
//
// Each use takes its own key, derived by HKDF-SHA256 from the set's key
// ("sgcl sealer v1 aead", "… mac", "… wrap"), so one key never serves two
// algorithms. A key's id is the first 4 bytes of HMAC-SHA256(key, "id").
//
// The formats, every integer big-endian:
//   sealed        1 || id (4) || nonce (24) || ciphertext || tag (16);
//                 additional data "sgcl-sealer-1" || purpose
//   signed token  base64url(2 || id (4) || expiry (8: Unix milliseconds) ||
//                 payload || HMAC (32)), the HMAC over everything before it
//                 and the purpose's length (4) and bytes
//   sealed token  base64url(3 || id (4) || nonce (24) || XChaCha20-Poly1305
//                 of expiry (8) || payload, tag (16)); additional data
//                 "sgcl-sealer-3" || purpose
//   stream        4 || id (4) || nonce (24) || the data key sealed under the
//                 wrap key (32 + 16): 77 bytes; then the data in chunks of
//                 65536 bytes (the last one shorter, empty only for empty
//                 data), each ChaCha20-Poly1305 under the data key with the
//                 nonce counter (11) || last (1) and the additional data
//                 "sgcl-sealer-4" || purpose
//
// Errors are crypto's: errc::authentication for sealed data that does not
// open — a key id the set does not hold answers as a wrong tag does, after
// the same work (no oracle of which keys exist) —, errc::verification for a
// signed token whose HMAC or purpose is wrong, errc::expired past a token's
// expiry (checked after its authenticity), errc::malformed for data of
// another version or too short to be one.
//
// Immutable: rotate() and retire() give a new sealer. The keys live in
// plain memory, never in managed memory: zeroed and freed by close(), the
// end of the set's work, for every copy at once (a use running on another
// thread finishes first; close() does not wait for it), else when the
// collector takes the state. After close() an operation with an expected
// answers errc::closed (the stream forms io::errc::closed), the others
// throw std::logic_error. A handle of one word; copies share the keys.
namespace sgcl::inline v1::crypto {
    class sealer {
        struct State;   // src/crypto/sealer.cpp

    public:
        struct key_info {
            uint32_t id = 0;
            time::datetime created;
            bool primary = false;
        };

        // Made by the factories: the state in the constructor
        sealer() = delete;

        // One new random key, the primary
        SGCL_API static sealer generate();

        // A set of one key of 32 bytes (the id derived from it); another
        // length is errc::invalid_key
        SGCL_API static expected<sealer, error> from_key(span<const byte> key);

        // The primary key and earlier ones, each 32 bytes; two keys of one
        // id, more than 1024 keys or another length is errc::invalid_key.
        // previous is a view of the caller's keys (an array or std::array
        // of secret_bytes on the stack, a std::vector): each copied once,
        // into the set's own block, never into managed memory
        SGCL_API static expected<sealer, error> from_keys(span<const byte> primary, span<const secret_bytes> previous);

        // A new random primary; this set's keys kept to open. More than 1024
        // keys is std::length_error (retire some)
        SGCL_API sealer rotate() const;

        // The set without the key of id (a set without it, unchanged); the
        // primary is never retired: std::invalid_argument
        SGCL_API sealer retire(uint32_t id) const;

        // The keys, the primary first
        SGCL_API vector<key_info> keys() const;

        // data sealed under the primary for purpose
        SGCL_API vector<byte> seal(span<const byte> data, string_view purpose) const;

        [[nodiscard]] SGCL_API expected<vector<byte>, error> open(span<const byte> sealed, string_view purpose) const;

        // The same into a secret_bytes (a key, a third party's token)
        [[nodiscard]] SGCL_API expected<secret_bytes, error> open_secret(span<const byte> sealed, string_view purpose) const;

        // A token whose payload anyone can read and only this set can make,
        // valid for valid_for from now (time::now(), which a manual clock
        // moves in tests). A payload that makes a token of more than 64 KiB
        // of text (about 48 KiB) is std::invalid_argument
        SGCL_API string sign_token(string_view payload, string_view purpose, duration valid_for) const;

        // The payload of a token sign_token made for purpose, not expired.
        // A token longer than 64 KiB, or not base64url without padding, is
        // errc::malformed before anything else
        [[nodiscard]] SGCL_API expected<string, error> verify_token(string_view token, string_view purpose) const;

        // The same with the payload encrypted
        SGCL_API string seal_token(string_view payload, string_view purpose, duration valid_for) const;

        [[nodiscard]] SGCL_API expected<string, error> open_token(string_view token, string_view purpose) const;

        // in, sealed into out under a fresh data key (the format above):
        // memory of one chunk whatever the size. An error of in or out is
        // theirs; past 2^32 chunks (256 TiB) is std::length_error
        SGCL_API expected<void, io::error> seal_stream(const io::reader& in, const io::writer& out, string_view purpose) const;

        // A stream seal_stream made, opened into out chunk by chunk: what
        // out has is authentic as far as it goes, and whole only when the
        // call succeeds (a cut stream, chunks swapped or changed: an error
        // after the chunks before them were written)
        [[nodiscard]] SGCL_API expected<void, io::error> open_stream(const io::reader& in, const io::writer& out, string_view purpose) const;

        // A stream's header (its first stream_header_size bytes, or more:
        // the rest is ignored) with the data key wrapped again under the
        // primary: the same length, written back over the old header, the
        // data untouched
        [[nodiscard]] SGCL_API expected<vector<byte>, error> rewrap(span<const byte> header) const;

        static constexpr size_t stream_header_size = 1 + 4 + 24 + 32 + 16;

        // The set kept between runs: every key sealed under a wrapping key
        // of 32 bytes (from the OS keyring, a KMS), as JSON text
        // {"v":1,"primary":id,"keys":[{"id":…,"created":…,"sealed":"…"}]};
        // a wrapping key of another length is std::invalid_argument
        SGCL_API string export_keys(span<const byte> wrapping_key) const;

        // The set of export_keys' text: more than 1 MiB of text or 1024
        // keys is errc::malformed, a key that does not open under the
        // wrapping key errc::authentication
        SGCL_API static expected<sealer, error> import_keys(string_view text, span<const byte> wrapping_key);

        // The set kept in the OS keyring (crypto::keyring) under (service,
        // account): read, or made and stored when there is none
        SGCL_API static expected<sealer, error> from_keyring(string_view service, string_view account);

        SGCL_API expected<void, error> to_keyring(string_view service, string_view account) const;

        // The end of the set's work: its keys zeroed and freed at once, or
        // by the last use running on another thread when it ends, for this
        // handle and every copy; a second call does nothing (RULES 3.17)
        SGCL_API void close() noexcept;

        // The same set object (a copy of it)
        SGCL_INLINE_HOT friend bool operator==(const sealer& a, const sealer& b) noexcept {
            return a._s == b._s;
        }

    private:
        tracked_ptr<State> _s;

        SGCL_API explicit sealer(tracked_ptr<State> s) noexcept;
    };
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::crypto::sealer) == 8);
    static_assert(alignof(sgcl::crypto::sealer) == 8);
    static_assert(sizeof(sgcl::crypto::sealer::key_info) == 32);
    static_assert(alignof(sgcl::crypto::sealer::key_info) == 8);
}
#endif
// ABI layout end
