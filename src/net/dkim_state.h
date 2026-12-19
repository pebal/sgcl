//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): the state of the types of
// sgcl/net/dkim.h, which the programs see declared only (DESIGN 571
// point 2; tools/move_bodies.py, HIDDEN)
#include <sgcl/async/coroutine.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/array.h>
#include <sgcl/core/clock.h>
#include <sgcl/core/detail/api.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>
#include <sgcl/crypto/sha256.h>
#include <sgcl/net/dns.h>
#include <sgcl/time/datetime.h>

#include <sgcl/net/dkim.h>
#include <sgcl/crypto/ed25519.h>
#include <sgcl/crypto/pkcs11.h>
#include <sgcl/crypto/rsa.h>
#include <src/crypto/detail/key_gate.h>
#include <src/net/detail/mail_auth.h>
#include <memory>
#include <vector>

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace sgcl::inline v1::net::dkim {
    namespace detail {

        struct DkimKey {
            optional<crypto::rsa::private_key> rsa;
            optional<crypto::ed25519::private_key> ed;
        };
    }
    namespace detail {
        inline constexpr std::string_view DkimDefaultHeaders[] = {
            "from", "reply-to", "subject", "date", "to", "cc", "resent-date", "resent-from", "resent-to", "resent-cc",
            "in-reply-to", "references", "list-id", "list-help", "list-unsubscribe", "list-subscribe", "list-post",
            "list-owner", "list-archive", "message-id", "mime-version", "content-type", "content-transfer-encoding"};

        // The body canonicalized (RFC 6376 §3.4.3, §3.4.4) into SHA-256,
        // its first limit bytes; total counts all of them
        struct DkimBody {
            crypto::sha256 h;
            bool relaxed = false;
            uint64_t limit = UINT64_MAX;
            uint64_t total = 0;
            uint64_t hashed = 0;
            std::string buf;
            size_t used = 0;        // the bytes of buf that hold output
            size_t empty_lines = 0;
            // lengths at which the hash so far is taken too, ascending (ARC:
            // the message signatures of one canonicalization with distinct
            // l=, all of them in one pass); at_stops gets one hash per stop
            // reached, in order
            std::vector<uint64_t> stops;
            std::vector<array<byte, 32>> at_stops;

            // n more bytes at buf's end, the buffer flushed into the hash first
            // when they would not fit
            SGCL_API char* room(size_t n);

            // what was written at room() counted, the part past l= dropped
            SGCL_API void take(size_t n);

            // The stops that fall within the `keep` bytes just written at
            // buf[used]: the hash up to each taken, the bytes after it moved
            // to the buffer's start
            SGCL_API void stop_within(size_t& keep);

            SGCL_API void flush();

            SGCL_API void line(std::string_view l);

            SGCL_API void body(std::string_view b);
        };

        SGCL_API array<byte, 32> dkim_body_hash(std::string_view body, canonicalization c, uint64_t limit, uint64_t& total);

        // A field relaxed (§3.4.2): the name in lower case, the value
        // unfolded, runs of WSP one SP, WSP around the colon and at the
        // value's ends dropped; CRLF after it
        SGCL_API void dkim_relaxed_field(std::string& out, const MailHeaderField& f);

        SGCL_API void dkim_field(std::string& out, const MailHeaderField& f, canonicalization c);

        // The fields h= names, each the last not yet taken of its name from
        // the bottom (§5.4.2); a name with none left adds nothing. The head
        // is indexed once by the names in lower case (a slot per name, the
        // lowest field not yet taken of it, and from each field the one
        // above it of its name), so that an h= of many names, present or
        // not, costs a lookup each and not a scan of the head each
        SGCL_API void dkim_selected(std::string& out, const vector<MailHeaderField>& fields, const vector<std::string_view>& names, canonicalization c);

        // The signature's own field with b='s value emptied (§3.7)
        SGCL_API std::string dkim_without_b(std::string_view raw);

        // The head's hash: the fields h= names, then the signature's own
        // field without its CRLF
        SGCL_API array<byte, 32> dkim_head_hash(const vector<MailHeaderField>& fields, const vector<std::string_view>& names, std::string_view own_raw, canonicalization c);

        SGCL_API bool dkim_number(std::string_view s, uint64_t& out) noexcept;

        SGCL_API vector<std::string_view> dkim_names(std::string_view h);

        SGCL_API optional<vector<byte>> dkim_base64(std::string_view v);

        inline int64_t dkim_unix(const optional<time::datetime>& t) noexcept {
            return t ? t->unix_seconds() : time::now().unix_seconds();
        }

        // The signature's fields, read from its tag list
        struct DkimSignature {
            string algorithm;
            dkim::algorithm alg = dkim::algorithm::rsa_sha256;
            vector<byte> b;
            vector<byte> bh;
            std::string domain;
            std::string selector;
            std::string identity;
            vector<std::string_view> names;
            canonicalization head = canonicalization::simple;
            canonicalization body = canonicalization::simple;
            uint64_t length = UINT64_MAX;
            string b_text;
        };

        SGCL_API bool dkim_fail(dkim::result& r, dkim::status s, const char* why);

        // §6.1.1: the tags a signature must have, their values, the
        // identity under the domain, the expiry
        SGCL_API bool dkim_parse_signature(std::string_view raw, int64_t now, DkimSignature& sig, dkim::result& r);

        // A key of the record (§3.6.1), checked against the signature
        struct DkimPublic {
            optional<crypto::rsa::public_key> rsa;
            optional<crypto::ed25519::public_key> ed;
            bool testing = false;
            bool strict = false;
        };

        // status::none when the record is no key at all (another TXT of the name)
        SGCL_API dkim::status dkim_parse_key(std::string_view text, const DkimSignature& sig, DkimPublic& key, const char*& why);

        // A message in CRLF, kept where it lies when it is one already
        struct DkimText {
            std::string copy;
            std::string_view view;

            SGCL_API explicit DkimText(std::string_view m);
        };

        // A signature's key asked of DNS at "s._domainkey.d" (§6.1.2): the
        // first TXT record that is a key for the signature's algorithm;
        // status pass with the key, else permerror (none, revoked, of
        // another kind) or temperror (DNS failed) with why
        struct DkimKeyLookup {
            dkim::status status = dkim::status::none;
            const char* why = "no key for signature";
            DkimPublic key;
        };

        // Never by multicast DNS: s= and d= are the sender's (a name under
        // .local is not found); within `deadline` when one is given (ARC's)
        SGCL_API async::task<DkimKeyLookup> dkim_fetch_key(std::string selector, std::string domain, dkim::algorithm alg, net::dns::options o,
                                                         time_point deadline = {});

        SGCL_API async::task<dkim::result> dkim_verify_one(MailSplit split, size_t index, int64_t now, net::dns::options o, time_point deadline = {});

        SGCL_API void dkim_fold(std::string& field, size_t& col, std::string_view piece);
    }
}

namespace sgcl::inline v1::net::dkim {
    namespace detail {
        struct SignerState {
            string domain;
            string selector;
            dkim::algorithm alg = dkim::algorithm::rsa_sha256;
            // plain: the signing key, a secret its holder zeroes (RULES 3.17); one key a signer (DESIGN 886)
            std::unique_ptr<DkimKey> key;                   // empty for a token's key; its keys read under a use of gate
            // rules-lint: ok no secret: a PKCS #11 token's key handle; the key stays on the token, which signs there; close()
            // marks the gate closed, so no use reaches it after
            optional<crypto::pkcs11::private_key> token;   // a key on a PKCS #11 token, which signs there (a handle: no secret here)
            // The uses of the key (and of the token's), published per thread:
            // every use is one synchronous signature or export; close()
            // ends the signer's work (DESIGN 1101)
            mutable crypto::detail::ThreadGate gate;

            // The keys destroyed, their bytes zeroed by their own destructors:
            // by close() or the last use after it, when no use reads them
            void wipe() const noexcept {
                if (key) {
                    key->rsa.reset();
                    key->ed.reset();
                }
            }
        };
    }
}
