//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API
#include <sgcl/core/detail/handle_word.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/family.h>
#include <sgcl/core/req.h>
#include <sgcl/io/error.h>
#include <sgcl/net/dns.h>
#include <sgcl/async/coroutine.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/crypto/family.h>
#include <sgcl/crypto/detail/key_types.h>
#include <sgcl/crypto/secret.h>
#include <sgcl/time/datetime.h>

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>

// DomainKeys Identified Mail (RFC 6376): a domain's signature over a
// message's head and body, made with a private key whose public half the
// domain publishes in DNS, and checked by a receiver against that record.
// rsa-sha256 and ed25519-sha256 (RFC 8463), both canonicalizations, l=;
// rsa-sha1 and RSA keys under 1024 bits refused (RFC 8301)
namespace sgcl::inline v1::net::dkim {
    enum class algorithm : uint8_t {
        rsa_sha256,       // RSA PKCS #1 v1.5 over SHA-256 (RFC 6376 §3.3.1)
        ed25519_sha256    // Ed25519 over SHA-256 of the head (RFC 8463)
    };

    enum class canonicalization : uint8_t {
        simple,   // the text as it is (§3.4.1, §3.4.3)
        relaxed   // whitespace and the case of names normalized (§3.4.2, §3.4.4)
    };

    // A signature's verdict as RFC 8601 §2.7.1 names it
    enum class status : uint8_t {
        none,        // the message has no signature
        pass,        // the signature verified
        fail,        // it did not: the head or the body changed
        policy,      // it verified but a local policy refused it
        neutral,     // it could not be processed (not made by this library)
        temperror,   // a failure that may pass: the key's lookup failed
        permerror    // one that will not: a malformed signature, no key, a revoked key, expired
    };

    // "pass", "fail", ... as Authentication-Results writes it
    SGCL_API string to_string(status s) noexcept;

    // How a message is signed. The fields signed are those of RFC 6376
    // §5.4.1 the message has, with Message-ID, MIME-Version and the
    // content fields, unless headers names them (From always); each named
    // once more than the message has it (oversign), so that no field of
    // the name can be added after
    struct sign_options {
        canonicalization header = canonicalization::relaxed;
        canonicalization body = canonicalization::relaxed;
        vector<string> headers;               // the names signed; empty: the default list
        bool oversign = true;
        string identity;                      // i= ("@mail.example.com", "user@example.com"); empty: none (@d)
        optional<uint64_t> body_length;       // l=: the first bytes of the body signed (RFC 6376 §8.2 advises against it)
        optional<time::datetime> time;        // t=; none: now
        duration expiration = {};             // x= is t= and this; zero: none
    };

    class signer;

    namespace detail {
        using namespace sgcl::net::detail;

        struct SignerState;   // src/net/dkim_state.h (the library's alone)

        struct SignerAccess;
    }

    // A signing identity: the domain (d=), the selector (s=) and the
    // private key, RSA (PKCS #8 or PKCS #1) or Ed25519 (PKCS #8). A handle
    // of one word whose state is made in the constructor; the key lives in
    // unmanaged memory and is never copied (copies of the handle share it),
    // as tls::identity's; close() zeroes it for every copy.
    class signer {
    public:
        // The identity by name, in the order of the DKIM-Signature field
        // (d=, then s=) and of the positional forms: the domain, the
        // selector, the private key in PEM (from_pem and the constructor;
        // empty for generate, which makes the key). The key is held by the
        // struct, a secret_text moved in ({.key_pem = key.to_pem()},
        // f.key_pem = std::move(pem)), so a key assigned from a temporary
        // stays; a view of it would be left on bytes zeroed at the end of the
        // statement. A copy of the struct copies the key into storage of its
        // own, zeroed when that copy goes; read through a const reference, a
        // fields value serves any number of calls
        struct fields {
            string domain;
            string selector;
            crypto::secret_text key_pem;
        };

        // The key in PEM (its first private key block); errc::malformed
        // or unsupported (crypto) as an io::error of op "dkim" for a key
        // of another kind or one that does not read, net::errc::invalid_address
        // for a domain or a selector that is no name
        SGCL_API static expected<signer, io::error> from_pem(string_view domain, string_view selector, span<const byte> key_pem) noexcept;

        // from_pem() with the identity named:
        // from_pem({.domain = …, .selector = …, .key_pem = …})
        static expected<signer, io::error> from_pem(const fields& f) noexcept {
            return from_pem(f.domain, f.selector, f.key_pem.as_span());
        }

        // The signer a key the program holds spells: from_pem's value or its
        // bad_expected_access<io::error> (DESIGN 234). The domain and the
        // selector are read, not kept: the signer keeps their lowered forms
        signer(string_view domain, string_view selector, span<const byte> key_pem)
        : signer(from_pem(domain, selector, key_pem).value()) {
        }

        explicit signer(const fields& f)
        : signer(from_pem(f.domain, f.selector, f.key_pem.as_span()).value()) {
        }

        // The identity of a key the program holds, RSA (rsa-sha256) or
        // Ed25519 (ed25519-sha256), or a key of those kinds on a PKCS #11
        // token: a key of another type does not compile. The module's key
        // is cloned into the signer's own unmanaged block; the program's
        // stays the program's. A token's key stays on the token, the signer
        // holding its handle (a copy, the same key): each signature is the
        // token's, on the calling thread (a task's worker for smtp::client's
        // dkim: the token's session signs one at a time, so messages signed
        // at once queue on its lock, each holding its worker, and mail faster
        // than the token, 2 to 10 a second for a card, can hold every worker
        // and stall the runtime; a signature on the blocking pool would lift
        // it, a later package), its error the error of sign (and
        // of arc::seal) as an io::error, and private_key_pem() is
        // std::logic_error; a token's key of another kind is
        // errc::unsupported (crypto) as an io::error of op "dkim".
        // net::errc::invalid_address as from_pem's for a domain or a
        // selector that is no name; a key moved from is std::logic_error
        static expected<signer, io::error> from_key(string_view domain, string_view selector, const req::declares<crypto::family::signer> auto& key)
        requires sgcl::detail::OneOf<decltype(key), crypto::detail::RsaPrivate, crypto::ed25519::private_key, crypto::pkcs11::private_key> {
            return _from_key(domain, selector, key);
        }

        // A new key: RSA of 2048 bits or Ed25519; record() is what to
        // publish, private_key_pem() what to keep. A domain or a selector
        // that is no name: bad_expected_access<io::error> of
        // net::errc::invalid_address
        SGCL_API static signer generate(string_view domain, string_view selector, dkim::algorithm a = dkim::algorithm::rsa_sha256);

        // generate() with the domain and the selector named:
        // generate({.domain = …, .selector = …}, a). The key is made, so
        // a key_pem given is std::invalid_argument
        SGCL_API static signer generate(const fields& f, dkim::algorithm a = dkim::algorithm::rsa_sha256);

        // None: every operation but operator bool and == throws
        // std::logic_error, and a place that keeps a signer (smtp's options)
        // refuses it with std::invalid_argument
        signer() noexcept = default;

        signer(const signer&) noexcept = default;
        signer& operator=(const signer&) noexcept = default;

        // The message with a DKIM-Signature field put first: the body hashed
        // as the options say, the fields named signed, the head hashed and
        // signed with the key. The message's line breaks are CRLF (a bare
        // LF is made CRLF); errc::malformed_message for a message without
        // a head, without From, or with a line of the head that is no field,
        // or l= past the body; errc::invalid_address for an identity outside
        // the signer's domain
        SGCL_API expected<string, io::error> sign(string_view message) const;
        SGCL_API expected<string, io::error> sign(string_view message, const sign_options& o) const;

        // d=, in lower case
        SGCL_API string domain() const;

        // s=, in lower case
        SGCL_API string selector() const;

        SGCL_API dkim::algorithm algorithm() const;

        // Where the key's record is published: "s2026._domainkey.example.com"
        SGCL_API string record_name() const;

        // The TXT record to publish there: "v=DKIM1; k=rsa; p=MIIBIjAN..."
        SGCL_API string record() const;

        // The private key as PEM, "PRIVATE KEY" over PKCS #8: a
        // secret_text, never managed memory, zeroed when it goes.
        // std::logic_error for a key on a token, which is not exported
        SGCL_API crypto::secret_text private_key_pem() const;

        // The end of the signer's work (RULES 3.17): its key zeroed and
        // freed at once, or by the last signature running on another
        // thread when it ends, for this handle and every copy (an smtp
        // client's options among them); a second call, or one on an empty
        // signer, does nothing. Then sign() (and arc::seal, smtp's dkim)
        // answers io::errc::closed, record() and private_key_pem() throw
        // std::logic_error; domain(), selector(), algorithm(),
        // record_name(), operator bool and == answer as before. A token's
        // key stays on the token: the signer stops signing with it
        SGCL_API void close() noexcept;

        explicit operator bool() const noexcept {
            return (bool)_s;
        }

        friend bool operator==(const signer& a, const signer& b) noexcept {
            return a._s == b._s;
        }

    private:
        friend struct detail::SignerAccess;
        friend struct sgcl::detail::HandleWord;

        SGCL_INLINE_HOT signer(sgcl::detail::FromWord, const tracked_ptr<detail::SignerState>& w) noexcept
        : _s(w) {
        }

        SGCL_INLINE_HOT tracked_ptr<detail::SignerState>& _handle_word() noexcept {
            return _s;
        }

        SGCL_INLINE_HOT const tracked_ptr<detail::SignerState>& _handle_word() const noexcept {
            return _s;
        }

        explicit signer(tracked_ptr<detail::SignerState> s) noexcept
        : _s(std::move(s)) {
        }

        // from_key of each kind: the names checked, the key cloned
        SGCL_API static expected<signer, io::error> _from_key(std::string_view domain, std::string_view selector, const crypto::detail::RsaPrivate& key);
        SGCL_API static expected<signer, io::error> _from_key(std::string_view domain, std::string_view selector, const crypto::ed25519::private_key& key);
        SGCL_API static expected<signer, io::error> _from_key(std::string_view domain, std::string_view selector, const crypto::pkcs11::private_key& key);

        tracked_ptr<detail::SignerState> _s;
    };

    // A signature's verdict: the status, the signing domain and selector,
    // the identity, the algorithm as the signature names it, b= (whose
    // first characters Authentication-Results gives as header.b), why it
    // did not pass, whether the key says it is in testing (t=y), and
    // whether l= left part of the body unsigned: such a signature passes
    // on its first l bytes, and whatever follows them (text added on the
    // way, RFC 6376 §8.2) was not checked
    struct result {
        dkim::status status = dkim::status::none;
        string domain;
        string selector;
        string identity;
        string algorithm;
        string signature;
        string reason;
        bool testing = false;
        bool body_partially_signed = false;
    };

    // How the signatures are checked: the resolver of the key records (the
    // module's own; servers empty: /etc/resolv.conf's), the signatures
    // checked (the first in the head; the rest ignored), the time x= is
    // compared against (none: now), and the time the whole verification
    // may take, its key lookups together (zero: no limit): a signature
    // whose key is not in by then is temperror. Each signature names a key
    // of its own: name servers that never answer would otherwise hold one
    // verification for the resolver's whole wait max_signatures times
    struct verify_options {
        net::dns::options dns;
        size_t max_signatures = 5;
        optional<time::datetime> at;
        duration timeout = 20 * second;
    };

    namespace detail {

        SGCL_API async::task<vector<dkim::result>> dkim_verify(string message, verify_options o);

        struct SignerAccess {
            // The state, or std::logic_error for an empty signer (DESIGN 782)
            SGCL_API static const SignerState& state(const signer& sg);

            // A digest signed with the signer's key, in base64 (b=); the
            // error of a token's key, as an io::error of op
            SGCL_API static expected<std::string, io::error> sign_digest(const signer& sg, const array<byte, 32>& hh, const char* op);

            SGCL_API static expected<string, io::error> sign(std::string_view message, const signer& sg, const sign_options& o);
        };
    }

    // A verdict per DKIM-Signature field, in the head's order (the first
    // max_signatures of them); none when the message has no signature.
    // Each key is asked of DNS ("s._domainkey.d"); a check never fails,
    // what went wrong is its status and reason
    // `verify(...)` on this thread, `co_await async_verify(...)` in a task
    [[nodiscard]] SGCL_API vector<result> verify(const string& message, const verify_options& o = {});

    SGCL_API async::task<vector<result>> async_verify(string message, verify_options o = {}) noexcept;
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::net::dkim::sign_options) == 96);
    static_assert(alignof(sgcl::net::dkim::sign_options) == 8);
    static_assert(sizeof(sgcl::net::dkim::signer) == 8);
    static_assert(alignof(sgcl::net::dkim::signer) == 8);
    static_assert(sizeof(sgcl::net::dkim::signer::fields) == 104);
    static_assert(alignof(sgcl::net::dkim::signer::fields) == 8);
    static_assert(sizeof(sgcl::net::dkim::result) == 64);
    static_assert(alignof(sgcl::net::dkim::result) == 8);
    static_assert(sizeof(sgcl::net::dkim::verify_options) == 112);
    static_assert(alignof(sgcl::net::dkim::verify_options) == 8);
}
#endif
// ABI layout end
