//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/crypto/constant_time.h>
#include <sgcl/crypto/secure_zero.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/detail/small_vector.h>

#include <concepts>
#include <cstddef>
#include <cstring>
#include <string>
#include <utility>

namespace sgcl::inline v1::txt {
    class format_sink;
    struct format_spec;
}

namespace sgcl::inline v1::crypto {
    template<size_t N>
    class secret;

    class secret_bytes;

    namespace detail {
        // The storage of a secret_bytes: 64 bytes inline, the wiping policy
        using SecretStorage = sgcl::detail::SmallVector<byte, 64, WipingPolicy>;

        // The way in for the types that make a secret: its bytes written
        // in place, never passed through a copy on the way
        struct SecretAccess {
            template<size_t N>
            SGCL_INLINE_HOT static secret<N> make() noexcept {
                return secret<N>();
            }

            template<size_t N>
            SGCL_INLINE_HOT static unsigned char* data(secret<N>& s) noexcept {
                return reinterpret_cast<unsigned char*>(s._bytes);
            }

            // n bytes copied into a secret_bytes in one go, without the
            // zero fill of secret_bytes(n) before them (secret_text's way in)
            SGCL_INLINE_HOT static secret_bytes bytes(const void* p, size_t n) noexcept;

            // The storage of a secret_bytes, for the library's builders of a
            // secret whose length shows on the way (openpgp's joined
            // partial bodies, its radix-64 output): append with doubling and
            // reserve, through the SmallVector with the wiping policy, whose
            // every block is zeroed when let go of
            SGCL_INLINE_HOT static SecretStorage& storage(secret_bytes& s) noexcept;
        };
    }

    // N bytes that are a secret — an ECDH shared secret, a private key's
    // scalar — held in the object itself (no allocation), so that they
    // have one place and the destructor can zero it. Move-only: a copy is
    // asked for by name with clone(); a move leaves the source zeroed; the
    // destructor zeroes the bytes with stores the compiler cannot drop
    // (secure_zero). Read through bytes(), a span of the bytes in the object, which
    // every function of the module that takes bytes takes (hkdf, hmac):
    // the secret outlives the call. Kept on the stack or in a unique_ptr it
    // is gone when its scope ends; in a managed object it stays in memory
    // until the cycle that finds that object dead.
    template<size_t N>
    class secret {
        friend struct detail::SecretAccess;

    public:
        static constexpr size_t size = N;

        secret(const secret&) = delete;
        secret& operator=(const secret&) = delete;

        SGCL_INLINE_HOT secret(secret&& other) noexcept {
            std::memcpy(_bytes, other._bytes, N);
            other._wipe();
        }

        SGCL_INLINE_HOT secret& operator=(secret&& other) noexcept {
            if (this != &other) {
                std::memcpy(_bytes, other._bytes, N);
                other._wipe();
            }
            return *this;
        }

        SGCL_INLINE_HOT ~secret() {
            _wipe();
        }

        SGCL_INLINE_HOT secret clone() const noexcept {
            secret s;
            std::memcpy(s._bytes, _bytes, N);
            return s;
        }

        SGCL_INLINE_HOT span<const byte> bytes() const noexcept {
            return span<const byte>(_bytes, N);
        }

        SGCL_INLINE_HOT operator span<const byte>() const noexcept {
            return bytes();
        }

        // The same bytes, compared in constant time
        SGCL_INLINE_HOT friend bool operator==(const secret& a, const secret& b) noexcept {
            return constant_time::equal(a.bytes(), b.bytes());
        }

    private:
        byte _bytes[N];

        secret() noexcept = default;

        SGCL_INLINE_HOT void _wipe() noexcept {
            detail::secure_zero(_bytes, N);
        }
    };

    // Bytes that are a secret, of a length known when the program runs: a key
    // read from a file, what HKDF or PBKDF2 derives, a key unwrapped (open_to,
    // decrypt_oaep_to), a private key's export, a password. Never in managed
    // memory: up to 64 bytes in the object itself (keys of 32, 48 or 64 bytes,
    // derived secrets, shared secrets: no allocation at all), past that in a
    // block of plain memory zeroed before it is freed, and the old block
    // zeroed when a growth leaves it. Move-only: a copy is asked for by name
    // with clone(); a move leaves the source empty. The destructor zeroes what
    // it held. Read and written through a span of its bytes, which every
    // function of the module that takes bytes takes: as_span(), or the
    // conversions, to span<const byte> where bytes are read and, from a
    // secret_bytes the program may change, to span<byte> where they are
    // written (open_to, decrypt_oaep_to, random::fill); no push_back, no
    // operator[]. Kept on the stack or in a unique_ptr its bytes are gone when
    // its scope ends; in a managed object the inline ones stay in managed
    // memory until the cycle that finds the object dead, so a secret_bytes
    // belongs on the stack or in plain memory. secret<N> is the one for a
    // length known when the program is compiled. The storage is the core's
    // SmallVector with the wiping policy (core/detail/small_vector.h,
    // secure_zero.h: WipingPolicy), which zeroes every byte it lets go of.
    class secret_bytes {
        friend struct detail::SecretAccess;

    public:
        static constexpr size_t inline_capacity = 64;
        static_assert(sizeof(detail::SecretStorage) >= inline_capacity, "the storage holds inline_capacity bytes inline");

        // Empty
        secret_bytes() noexcept = default;

        // n bytes, all zero
        SGCL_INLINE_HOT explicit secret_bytes(size_t n) noexcept
        : _bytes(n) {
        }

        // A copy of a secret<N>'s bytes, asked for by name as secret_text(s)
        // is: where a secret_bytes is wanted (a field of options), the
        // secret<N> stays as it was (DESIGN 838)
        template<size_t N>
        SGCL_INLINE_HOT explicit secret_bytes(const secret<N>& s) noexcept {
            _bytes.assign(s.bytes().data(), N);
        }

        secret_bytes(const secret_bytes&) = delete;
        secret_bytes& operator=(const secret_bytes&) = delete;

        secret_bytes(secret_bytes&&) noexcept = default;
        secret_bytes& operator=(secret_bytes&&) noexcept = default;

        SGCL_INLINE_HOT secret_bytes clone() const noexcept {
            secret_bytes s(size());
            sgcl::detail::copy_bytes(s._bytes.data(), _bytes.data(), size());
            return s;
        }

        SGCL_INLINE_HOT span<const byte> as_span() const noexcept {
            return span<const byte>(_bytes.data(), _bytes.size());
        }

        SGCL_INLINE_HOT span<byte> as_span() noexcept {
            return span<byte>(_bytes.data(), _bytes.size());
        }

        // As secret<N>: where the module takes bytes, a secret_bytes is taken
        SGCL_INLINE_HOT operator span<const byte>() const noexcept {
            return as_span();
        }

        // Where the module writes bytes (an AEAD's open_to, RSA's
        // decrypt_oaep_to, random::fill), a secret_bytes the program may
        // change is taken as the output. Only an lvalue: the bytes written
        // into one about to go would be read by no one
        SGCL_INLINE_HOT operator span<byte>() & noexcept {
            return as_span();
        }

        SGCL_INLINE_HOT size_t size() const noexcept {
            return _bytes.size();
        }

        SGCL_INLINE_HOT bool empty() const noexcept {
            return _bytes.empty();
        }

        // n bytes: the first min(n, size()) kept, the rest zero. Past the
        // capacity a new block of exactly n (the old one, or the inline
        // bytes, zeroed); a shrink zeroes the bytes it drops and keeps the
        // room
        SGCL_INLINE_HOT void resize(size_t n) noexcept {
            _bytes.resize(n);
        }

        // The same bytes, compared in constant time (the lengths are not
        // secret: of different lengths, unequal at once)
        SGCL_INLINE_HOT friend bool operator==(const secret_bytes& a, const secret_bytes& b) noexcept {
            return a.size() == b.size() && constant_time::equal(a.as_span(), b.as_span());
        }

    private:
        detail::SecretStorage _bytes;   // inline_capacity bytes inline
    };

    SGCL_INLINE_HOT detail::SecretStorage& detail::SecretAccess::storage(secret_bytes& s) noexcept {
        return s._bytes;
    }

    SGCL_INLINE_HOT secret_bytes detail::SecretAccess::bytes(const void* p, size_t n) noexcept {
        secret_bytes s;
        s._bytes.assign(static_cast<const byte*>(p), n);   // one compare: the inline bytes, or a block of exactly n
        return s;
    }

    // Text that is a secret — a password, a passphrase, a token, an API
    // secret, a seed written as text — in the storage of secret_bytes: 64
    // bytes in the object itself, past them a block of plain memory zeroed
    // before it is freed and when it grows (DESIGN 761). Made from a
    // literal (a designated initializer and an assignment take it) or, by
    // name, from any text: into a secret is always a copy. Read where it
    // is used, through as_string_view(), a view of the object's own bytes
    // that lives as long as the object and dies at clear(); never a
    // string: it declares no family (family::text would let `string s =
    // secret;` compile and every keep-form of the library copy it into
    // memory nobody zeroes), so a string is made of it only by a line that
    // says so, string(s.as_string_view()). The copy constructor is explicit:
    // a struct or a container that holds one copies it when it is copied
    // (an aggregate's implicit copy direct-initializes its members, each
    // copy its own storage, zeroed when it goes), while the object alone is
    // copied by clone() or secret_text(s) and never by passing it —
    // `secret_text b = a;`, a by-value call with an lvalue and `return s;`
    // of a reference do not compile. A move leaves the source empty, its
    // bytes zeroed. Compared in constant time (the lengths are not secret);
    // no hash and no order: a secret keys no map (a key is derived from it
    // under a random key, never the secret). [REDACTED] in every text form.
    // A long-lived holder calls clear() when its work ends (a close, an
    // error), not in a destructor the collector runs later (RULES 3.17).
    class secret_text {
    public:
        static constexpr size_t inline_capacity = secret_bytes::inline_capacity;

        // Empty
        secret_text() noexcept = default;

        // A literal or an array of char: its characters up to its first
        // NUL or its end, copied
        template<size_t N>
        secret_text(const char (&text)[N]) noexcept
        : secret_text(string_view(text, _up_to_nul(text, N))) {
        }

        // Any text, copied: the one way a string, a std::string or a view
        // becomes a secret, spelled at the site
        explicit secret_text(string_view text) noexcept
        : _bytes(detail::SecretAccess::bytes(text.data(), text.size())) {
        }

        // The bytes of a secret_bytes taken over, no copy: what
        // read_password and read_secret give, as text
        explicit secret_text(secret_bytes&& bytes) noexcept
        : _bytes(std::move(bytes)) {
        }

        template<std::same_as<std::nullptr_t> P>
        secret_text(P) = delete;

        // The copy by name; an aggregate holding one copies it with itself
        SGCL_API explicit secret_text(const secret_text& other) noexcept;
        SGCL_API secret_text& operator=(const secret_text& other) noexcept;

        secret_text(secret_text&&) noexcept = default;
        secret_text& operator=(secret_text&&) noexcept = default;

        // Zeroes what it held
        ~secret_text() = default;

        SGCL_API secret_text clone() const noexcept;

        // The text, read where it is used: a view of the object's own
        // bytes, which lives as long as the object and dies at clear();
        // never kept (RULES 4 "Text in")
        string_view as_string_view() const noexcept {
            return string_view(reinterpret_cast<const char*>(_bytes.as_span().data()), _bytes.size());
        }

        // The same bytes
        span<const byte> as_span() const noexcept {
            return span<const byte>(_bytes.as_span().data(), _bytes.size());
        }

        // The bytes, for a function that takes a secret's bytes (hkdf,
        // argon2, pbkdf2 take a span<const byte>, which a secret_bytes
        // converts to)
        const secret_bytes& bytes() const noexcept {
            return _bytes;
        }

        // The storage handed over, no copy; this object is left empty
        secret_bytes into_bytes() && noexcept {
            return std::move(_bytes);
        }

        size_t size() const noexcept {
            return _bytes.size();
        }

        bool empty() const noexcept {
            return _bytes.empty();
        }

        // Zeroed and empty, its block freed: what a holder calls when its
        // work ends
        SGCL_API void clear() noexcept;

        // The same text, compared in constant time (the lengths are not
        // secret: of different lengths, unequal at once)
        SGCL_API friend bool operator==(const secret_text& a, const secret_text& b) noexcept;

        // The same as text, in constant time (a test, a verifier of the
        // same length)
        SGCL_API bool equals(string_view text) const noexcept;

    private:
        secret_bytes _bytes;

        static constexpr size_t _up_to_nul(const char* text, size_t n) noexcept {
            const char* nul = std::char_traits<char>::find(text, n, '\0');
            return nul ? size_t(nul - text) : n;
        }
    };

    namespace detail {
        // "[REDACTED]" into a sink (src/crypto/secret_text.cpp)
        SGCL_API void write_redacted(txt::format_sink& out) noexcept;
    }

    // A secret's text form, everywhere a text is made of it — txt::format,
    // print, a log's attribute, a mapper's text — is [REDACTED]; its bytes
    // are never read for it (DESIGN 625). A program that means to write the
    // bytes passes as_span() / bytes() itself
    SGCL_INLINE_HOT void format_value(txt::format_sink& out, const secret_bytes&, const txt::format_spec&) noexcept {
        detail::write_redacted(out);
    }

    template<size_t N>
    SGCL_INLINE_HOT void format_value(txt::format_sink& out, const secret<N>&, const txt::format_spec&) noexcept {
        detail::write_redacted(out);
    }

    SGCL_INLINE_HOT void format_value(txt::format_sink& out, const secret_text&, const txt::format_spec&) noexcept {
        detail::write_redacted(out);
    }
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::crypto::secret_bytes) == 88);
    static_assert(alignof(sgcl::crypto::secret_bytes) == 8);
    static_assert(sizeof(sgcl::crypto::secret_text) == 88);
    static_assert(alignof(sgcl::crypto::secret_text) == 8);
}
#endif
// ABI layout end
