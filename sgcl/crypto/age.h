//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/async/coroutine.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/handle_word.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/family.h>
#include <sgcl/core/req.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/io/detail/bind.h>
#include <sgcl/io/error.h>
#include <sgcl/io/family.h>
#include <sgcl/io/mixin/reader.h>
#include <sgcl/io/mixin/writer.h>
#include <sgcl/crypto/ed25519.h>
#include <sgcl/crypto/error.h>
#include <sgcl/crypto/family.h>
#include <sgcl/crypto/rsa.h>
#include <sgcl/crypto/secret.h>
#include <sgcl/crypto/x25519.h>
#include <sgcl/io/reader.h>
#include <sgcl/io/writer.h>

#include <concepts>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// age (age-encryption.org/v1, C2SP), the file encryption of the age and
// rage tools, sops and chezmoi: a file encrypted to recipients — X25519 keys
// ("age1…"), SSH keys (ssh-ed25519 and ssh-rsa) — or under a passphrase
// (scrypt). A random file key of 16 bytes is wrapped to each recipient in a
// stanza of the header; the header is closed by an HMAC under a key of the
// file key; the payload is STREAM: chunks of 64 KiB of ChaCha20-Poly1305
// under a key of the file key and a random nonce, each chunk's nonce its
// number and whether it is the last, so that a chunk cannot be dropped,
// moved or added.
//
// One-shot forms for data in memory (encrypt, decrypt, with the ASCII armor
// optional) and two streams, age::writer and age::reader, over any
// io::writer and io::reader, a chunk of memory at a time.
namespace sgcl::inline v1::crypto::detail::age {
    using Bytes = std::vector<unsigned char>;
    struct Stanza;   // src/crypto/detail/age_format.h (the library's)
}

namespace sgcl::inline v1::crypto::age {
    class identity;

    namespace detail {
        using namespace sgcl::crypto::detail;
        using namespace sgcl::crypto::detail::age;

        struct Unwrapper;   // src/crypto/age_state.h (the library's alone)
        struct NewFile;     // src/crypto/age_state.h (the library's alone)
    }

    // Whom a file is encrypted to: an X25519 public key ("age1…") or an SSH
    // public key (ssh-ed25519, ssh-rsa). A value: copied, compared, kept in
    // a vector; it holds no tracked word
    class recipient {
        friend class identity;
        friend struct detail::Unwrapper;

    public:
        enum class kind : uint8_t { x25519, ssh_ed25519, ssh_rsa };

        // "age1…" (Bech32), or an OpenSSH public-key line, "ssh-ed25519
        // AAAA… comment" or "ssh-rsa AAAA… comment" (the comment
        // optional): errc::invalid_key for anything else, errc::unsupported
        // for an RSA key under 2048 bits
        static expected<recipient, error> parse(string_view text) {
            return _parse(text);
        }

        SGCL_API explicit recipient(string_view text);

        // A char array is read up to its first NUL or its end, never past
        // (RULES 4, DESIGN 980): the better match for an array, which never
        // decays into the view's strlen
        template<size_t N>
        explicit recipient(const char (&text)[N])
        : recipient(sgcl::detail::array_text<char, std::char_traits<char>>(text)) {
        }

        recipient(std::nullptr_t) = delete;

        // A public key of a kind age encrypts to: X25519 ("age1…"), Ed25519
        // as ssh-ed25519 (its wire encoding the stanza's tag), RSA as ssh-rsa
        // (under 2048 bits std::invalid_argument); a key of another kind does
        // not compile (the closed list asked before the family, as a
        // converting constructor's constraint is: DESIGN 744 point 1, 788)
        template<class K>
        requires sgcl::detail::OneOf<K, x25519::public_key, ed25519::public_key, rsa::public_key> && req::declares<K, family::public_key>
        explicit recipient(const K& key) noexcept(std::same_as<K, x25519::public_key>)
        : recipient(_of_key(), key) {
        }

        // The kind of key
        SGCL_INLINE_HOT kind type() const noexcept {
            return _kind;
        }

        // "age1…", or the OpenSSH line of the key without a comment
        SGCL_API string to_string() const;

        SGCL_INLINE_HOT friend bool operator==(const recipient& a, const recipient& b) noexcept {
            return a._kind == b._kind && std::memcmp(a._key, b._key, 32) == 0 && a._wire == b._wire;
        }

    private:
        kind _kind = kind::x25519;
        unsigned char _key[32] = {};        // X25519's u (an ssh-ed25519 key's converted)
        detail::Bytes _wire;              // an SSH key's wire encoding
        optional<rsa::public_key> _rsa;

        recipient() noexcept = default;

        // The constructor of each kind
        struct _of_key {};
        SGCL_API recipient(_of_key, const x25519::public_key& key) noexcept;
        SGCL_API recipient(_of_key, const ed25519::public_key& key);
        SGCL_API recipient(_of_key, const rsa::public_key& key);

        SGCL_API static expected<recipient, error> _parse(std::string_view t);

        SGCL_API static expected<recipient, error> from_rsa(const rsa::public_key& key);

        SGCL_API static recipient _parse_or_throw(string_view text);

        SGCL_API static recipient _rsa_or_throw(const rsa::public_key& key);

        // The stanza of file_key for this recipient
        SGCL_API detail::Stanza _stanza(const unsigned char* file_key) const;
    };

    // Who decrypts: an X25519 identity ("AGE-SECRET-KEY-1…") or an SSH
    // private key, Ed25519 or RSA. Move-only: the key in the object's own
    // bytes (an RSA key in its words), zeroed when it goes
    class identity {
        friend struct detail::Unwrapper;

    public:
        // A new X25519 identity of random bytes
        static identity generate() noexcept {
            return identity(x25519::private_key::generate());
        }

        // The first "AGE-SECRET-KEY-1…" line of text (a key file's bytes:
        // lines that begin with '#' and empty lines skipped):
        // errc::invalid_key when there is none or it is not one
        SGCL_API static expected<identity, error> parse(span<const byte> text);

        // The identity of a private key, moved in: X25519, an SSH Ed25519
        // key (its X25519 scalar the first half of SHA-512 of its seed, as
        // the key signs with), an SSH RSA key (2048 bits and more; under,
        // std::invalid_argument); a key of another kind does not compile
        template<class K>
        requires sgcl::detail::OneOf<K, x25519::private_key, ed25519::private_key, rsa::private_key> && req::declares<K, family::private_key>
        explicit identity(K key) noexcept(std::same_as<K, x25519::private_key>)
        : identity(_of_key(), std::move(key)) {
        }

        identity(identity&&) noexcept = default;
        identity& operator=(identity&&) noexcept = default;
        identity(const identity&) = delete;
        identity& operator=(const identity&) = delete;

        SGCL_API identity clone() const;

        SGCL_INLINE_HOT recipient::kind type() const noexcept {
            return _kind;
        }

        // The recipient a file for this identity is encrypted to
        SGCL_API recipient to_recipient() const;

        // "AGE-SECRET-KEY-1…", a secret: a secret_text (plain memory zeroed
        // when it goes, read through as_string_view()), written straight
        // into it; an X25519 identity's alone (std::logic_error for an SSH
        // key, which is written in its own format)
        SGCL_API secret_text to_secret_text() const;

    private:
        x25519::private_key _x;
        optional<ed25519::private_key> _ed;
        optional<rsa::private_key> _rsa;
        recipient::kind _kind;

        // The constructor of each kind
        struct _of_key {};

        identity(_of_key, x25519::private_key key) noexcept
        : _x(std::move(key)), _kind(recipient::kind::x25519) {
        }

        identity(_of_key, ed25519::private_key key)
        : _x(_scalar_of(key)), _ed(std::move(key)), _kind(recipient::kind::ssh_ed25519) {
        }

        SGCL_API identity(_of_key, rsa::private_key key);

        SGCL_API static x25519::private_key _scalar_of(const ed25519::private_key& key);
    };

    // What the one-shot encrypt does beside the recipients
    struct options {
        bool armor = false;      // the ASCII armor, "-----BEGIN AGE ENCRYPTED FILE-----", for text channels
        int work_factor = 18;    // encrypt_with_passphrase: scrypt's N = 2^work_factor, 1..30 (age's default)
    };

    // plaintext encrypted to the recipients: the file's bytes
    SGCL_API vector<byte> encrypt(span<const byte> plaintext, const vector<recipient>& to, const options& o = {});

    SGCL_API vector<byte> encrypt(span<const byte> plaintext, const recipient& to, const options& o = {});

    // plaintext encrypted under a passphrase (scrypt, o.work_factor)
    SGCL_API vector<byte> encrypt_with_passphrase(span<const byte> plaintext, span<const byte> passphrase, const options& o = {});

    // The plaintext of a file (binary or armored) for id
    [[nodiscard]] SGCL_API expected<vector<byte>, error> decrypt(span<const byte> file, const identity& id);

    // The plaintext of a file encrypted under passphrase; a work factor
    // past max_work_factor is errc::unsupported, not tried. 18 by default
    // (256 MiB of memory, the writer's own default, the module's cap for a
    // derivation from outside; DESIGN 1000): age's 22 is 4 GiB and seconds
    // a header of 200 bytes can ask, which Go's age itself calls unsuited
    // to files from outside. A program raises it for files it trusts
    [[nodiscard]] SGCL_API expected<vector<byte>, error> decrypt_with_passphrase(span<const byte> file, span<const byte> passphrase,
                                                                             int max_work_factor = 18);

    namespace detail {
        // The state of a writer, the object its handles share: the stream
        // out, the sealer (its key) and the bytes not yet written out
        struct WriterState;   // src/crypto/age_state.h (the library's alone)

        // The state of a reader, the object its handles share: the stream
        // in, the identity (cloned) or the passphrase until the header is
        // read, the header's bytes until they are whole, the opener, the
        // plaintext not yet handed out, the first error
        struct ReaderState;   // src/crypto/age_state.h (the library's alone)

        inline io::error io_error(const error& e, const char* op) {
            return io::error(make_error_code(e.code()), string(op), e.message());
        }
    }

    // A stream that encrypts what is written to it into out: the header
    // and the nonce at the first write, a chunk sealed each 64 KiB, the last
    // one at close (which out stays open after). A writer not closed leaves
    // a file that does not decrypt: the last chunk is the proof of the end.
    // The first error of out is kept: every later write returns it and
    // writes nothing, close returns it, last_error() shows it; the key is
    // let go of at that error or at close. A handle of one word: a copy is the same writer (one
    // stream, one sealer); a moved-from writer is the same writer. A
    // default-constructed writer is empty (!w): every operation but
    // operator bool and == throws std::logic_error at the call, an async
    // form before a task is made
    class writer final
    : public io::mixin::writer<writer> {
    public:
        using families = sgcl::families<io::family::closer, io::family::writer>;

        using io::mixin::writer<writer>::write;
        using io::mixin::writer<writer>::async_write;

        writer() noexcept = default;

        SGCL_API writer(const io::writer& out, const vector<recipient>& to);

        SGCL_API writer(const io::writer& out, const recipient& to);

        // Under a passphrase (scrypt, N = 2^work_factor)
        SGCL_API static writer with_passphrase(const io::writer& out, span<const byte> passphrase, int work_factor = 18);

        SGCL_API expected<size_t, io::error> write(span<const byte> data) const;

        SGCL_API async::task<expected<size_t, io::error>> async_write(slice<const byte> data) const;

        // The last chunk written; out stays open. A second close does nothing
        SGCL_API expected<void, io::error> close() const;

        SGCL_API async::task<expected<void, io::error>> async_close() const;

        // The first error of out, kept: what every later write and close
        // returns; none before it
        SGCL_API const optional<io::error>& last_error() const;

        // Whether this handle holds a writer
        SGCL_INLINE_HOT explicit operator bool() const noexcept {
            return bool(_s);
        }

        // The same writer: the same state
        SGCL_INLINE_HOT friend bool operator==(const writer& a, const writer& b) noexcept {
            return a._s == b._s;
        }

    private:
        friend struct io::detail::HandleAccess;
        friend struct sgcl::detail::HandleWord;

        // The handle's word, for the atomics (core/detail/handle_word.h)
        SGCL_INLINE_HOT writer(sgcl::detail::FromWord, const tracked_ptr<detail::WriterState>& w) noexcept
        : _s(w) {
        }

        SGCL_INLINE_HOT tracked_ptr<detail::WriterState>& _handle_word() noexcept {
            return _s;
        }

        SGCL_INLINE_HOT const tracked_ptr<detail::WriterState>& _handle_word() const noexcept {
            return _s;
        }

        SGCL_INLINE_HOT const tracked_ptr<detail::WriterState>& _stream_state() const noexcept {
            return _s;
        }

        tracked_ptr<detail::WriterState> _s;
    };

    // A stream that decrypts in: the header read and its file key unwrapped
    // at the first read (the identity is kept, cloned, until then), the
    // plaintext of each chunk handed out once its tag is checked. A file cut
    // short or damaged fails the read that reaches the damage with the
    // crypto error's code (errc::authentication, errc::malformed), an error
    // of in the read that meets it, and every read after either with the
    // same error; what was handed out before was authentic. The identity
    // and the key are let go of at the end, at the first error or at
    // close. A handle of one word: a copy is the same reader (one
    // position, one error); a moved-from reader is the same reader. A
    // default-constructed reader is empty (!r): every operation but
    // operator bool and == throws std::logic_error at the call, an async
    // form before a task is made
    class reader final : public io::mixin::reader<reader> {
    public:
        using families = sgcl::families<io::family::closer, io::family::reader>;

        using io::mixin::reader<reader>::read_full;

        reader() noexcept = default;

        SGCL_API reader(const io::reader& in, const identity& id);

        // Under a passphrase; a work factor past max_work_factor refused (18
        // by default, 256 MiB, as decrypt_with_passphrase)
        SGCL_API static reader with_passphrase(const io::reader& in, span<const byte> passphrase, int max_work_factor = 18);

        SGCL_API expected<size_t, io::error> read(span<byte> out) const;

        SGCL_API async::task<expected<size_t, io::error>> async_read(slice<byte> out) const;

        // The stream left before its end, or after it: the identity, the
        // key and what was not handed out let go of now; in stays open.
        // Every later read is io::errc::closed. A second close does nothing
        SGCL_API expected<void, io::error> close() const;

        SGCL_API async::task<expected<void, io::error>> async_close() const;

        // Whether this handle holds a reader
        SGCL_INLINE_HOT explicit operator bool() const noexcept {
            return bool(_s);
        }

        // The same reader: the same state
        SGCL_INLINE_HOT friend bool operator==(const reader& a, const reader& b) noexcept {
            return a._s == b._s;
        }

    private:
        friend struct io::detail::HandleAccess;
        friend struct sgcl::detail::HandleWord;

        SGCL_INLINE_HOT reader(sgcl::detail::FromWord, const tracked_ptr<detail::ReaderState>& w) noexcept
        : _s(w) {
        }

        SGCL_INLINE_HOT tracked_ptr<detail::ReaderState>& _handle_word() noexcept {
            return _s;
        }

        SGCL_INLINE_HOT const tracked_ptr<detail::ReaderState>& _handle_word() const noexcept {
            return _s;
        }

        SGCL_INLINE_HOT const tracked_ptr<detail::ReaderState>& _stream_state() const noexcept {
            return _s;
        }

        tracked_ptr<detail::ReaderState> _s;
    };
}

// The writer and the reader are handles: a stream made of one (io::writer(w),
// io::reader(r), io::copy) binds its state, not the handle (DESIGN 866); an
// empty one throws its logic_error at the call, the forms of mixin::writer
// and mixin::reader too (io/detail/bind.h: EmptyHandle; DESIGN 782)
namespace sgcl::inline v1::io::detail {
    template<>
    inline constexpr bool IsStreamHandle<crypto::age::writer> = true;

    template<>
    struct EmptyHandle<crypto::age::writer> {
        static constexpr const char* name = "crypto::age::writer";
    };

    template<>
    inline constexpr bool IsStreamHandle<crypto::age::reader> = true;

    template<>
    struct EmptyHandle<crypto::age::reader> {
        static constexpr const char* name = "crypto::age::reader";
    };

    // the states' tables of methods, made by the library where the states
    // are complete (src/crypto/age.cpp)
    template<>
    SGCL_API const WriterTable& writer_table<crypto::age::detail::WriterState>() noexcept;

    template<>
    SGCL_API const ReaderTable& reader_table<crypto::age::detail::ReaderState>() noexcept;
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::crypto::age::recipient) == 144);
    static_assert(alignof(sgcl::crypto::age::recipient) == 8);
    static_assert(sizeof(sgcl::crypto::age::identity) == 472);
    static_assert(alignof(sgcl::crypto::age::identity) == 8);
    static_assert(sizeof(sgcl::crypto::age::options) == 8);
    static_assert(alignof(sgcl::crypto::age::options) == 4);
    static_assert(sizeof(sgcl::crypto::age::writer) == 8);
    static_assert(alignof(sgcl::crypto::age::writer) == 8);
    static_assert(sizeof(sgcl::crypto::age::reader) == 8);
    static_assert(alignof(sgcl::crypto::age::reader) == 8);
}
#endif
// ABI layout end
