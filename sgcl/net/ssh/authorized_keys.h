//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/io/error.h>
#include <sgcl/net/ip.h>
#include <sgcl/net/ssh/keys.h>
#include <sgcl/core/detail/handle_word.h>

#include <concepts>
#include <cstddef>
#include <cstdint>
#include <string_view>
#include <utility>

// OpenSSH's authorized_keys file (sshd(8), "AUTHORIZED_KEYS FILE FORMAT"):
// the keys a server lets a user in with, a line "[options] type base64
// [comment]", the options a comma's list of names and name="value" pairs
// (a value quoted, \" inside it). What a server does with the options is
// its own (this module's server runs no command of its own); cert-authority
// marks a key that signs users' certificates, principals="…" the names a
// certificate must hold for it, expiry-time="YYYYMMDD[HHMM[SS]][Z]" the end
// of the line's validity. allows() answers an authorization carrying the
// line it decided by, which ssh::server applies to the login (a forced
// command, no terminal, no forwarding, the places a forwarding may go, an
// environment), as sshd applies it.
namespace sgcl::inline v1::net::ssh {
    namespace detail {
        // The options in front of a key, read: false for a list that does
        // not end before the key (an open quote)
        SGCL_API bool read_key_options(std::string_view& line, vector<pair<string, string>>& out);

        // Whether a line's from="…" lets an address in, as sshd's
        // match_host_and_ip decides it without the client's host name (no
        // reverse lookup here): patterns between commas, each an address
        // with * and ?, or a CIDR block, '!' in front negating it; a negated
        // match refuses, else any match lets in. A list that cannot be
        // read (a block that does not parse, an empty pattern) lets no one in
        SGCL_API bool from_allows(std::string_view list, const ip_address& from) noexcept;

        SGCL_API bool is_key_type(std::string_view word) noexcept;

        // "YYYYMMDD[HHMM[SS]]" in the system's zone, or with a "Z" (or
        // "z") after it in UTC, as seconds since 1970
        SGCL_API optional<int64_t> expiry_time(std::string_view v);
    }

    class authorized_keys;
    class authorization;

    namespace detail {
        struct AuthorizedKeysState;
    }

    // The keys a server lets users in with: a handle of one word over the
    // lines read, its copies the same set; read-only once made, so safe
    // from many threads
    class authorized_keys {
    public:
        // A line: its key and its options in their order
        struct entry {
            ssh::public_key key;
            vector<pair<string, string>> options;

            // Whether the line has the option (its value: option()), the
            // name read without case as sshd reads it ("No-Pty" is no-pty)
            SGCL_API bool has(std::string_view name) const noexcept;

            // The value of an option, empty when the line has none; the
            // name read without case, the first of the line's that matches
            SGCL_API string option(std::string_view name) const noexcept;
        };

        // An empty set
        SGCL_API authorized_keys() noexcept;

        // The lines of a file; lines that cannot be read passed over
        SGCL_API static expected<authorized_keys, io::error> load(string_view path) noexcept;

        // The lines of a text
        SGCL_API static authorized_keys parse(string_view text) noexcept;

        // The line of a key: a plain key's own line (not a cert-authority
        // one), a certificate's authority's cert-authority line, the first
        // of the file's; nullopt when there is none. A line sshd(8) refuses
        // for its options is given too, as written (allows() lets no one in
        // by it)
        SGCL_API optional<entry> find(const ssh::public_key& key) const noexcept;

        // Whether the key lets the user in, as sshd decides it: a plain
        // key's line, or a certificate signed by a cert-authority line's key
        // that verifies, of the user type, valid now, with no critical
        // option but force-command and source-address (each once), whose principals
        // hold the user (or one of the line's principals="…" when it has
        // them); a line past its expiry-time lets no one in. The address
        // options are not read here: a line with from="…" lets no one in by
        // this form, which knows no address (DESIGN 547: allows(login) reads
        // it); the certificate's source-address by ssh::server before it asks.
        // A line whose options sshd(8)'s parser refuses lets no one in
        // (DESIGN 1485): a name it does not know (a misspelt restriction),
        // a flag given a value (no-pty="x"), an option lacking its value
        // (command alone; command="" reads), an empty value, a second
        // from=, command= or principals=, principals= without
        // cert-authority, a value it does not read (tunnel, permitopen,
        // permitlisten, environment, expiry-time); of two expiry-times the
        // earliest holds; option names are read without case. Only the
        // key's first line is read, where sshd goes on to a later line of
        // the same key when one refuses. The answer carries the line it
        // decided by (authorization::line), whose options ssh::server
        // applies when a check hook answers it
        SGCL_API authorization allows(string_view user, const ssh::public_key& key) const noexcept;

        // The same for a login as ssh::server gives it to check_key_login:
        // the user and the key as above, and the client's address held to
        // the line's from="…" (addresses with * and ?, CIDR blocks, '!' in
        // front refusing; no host names: nothing is looked up); a line
        // whose options sshd(8) refuses lets no one in, as above; the line
        // carried in the answer
        SGCL_API authorization allows(const key_login& login) const noexcept;

    private:
        // allows' decision on a found line (its index in the lines held),
        // the address options left to the caller
        SGCL_API bool _allows(string_view user, const ssh::public_key& key, size_t line) const noexcept;

    public:

        // The lines held
        SGCL_API size_t size() const noexcept;

    private:
        friend struct sgcl::detail::HandleWord;

        SGCL_INLINE_HOT authorized_keys(sgcl::detail::FromWord, const tracked_ptr<detail::AuthorizedKeysState>& w) noexcept
        : _s(w) {
        }

        SGCL_INLINE_HOT tracked_ptr<detail::AuthorizedKeysState>& _handle_word() noexcept {
            return _s;
        }

        SGCL_INLINE_HOT const tracked_ptr<detail::AuthorizedKeysState>& _handle_word() const noexcept {
            return _s;
        }

        tracked_ptr<detail::AuthorizedKeysState> _s;
    };

    // What a check of a key answers (ssh::server's check_public_key and
    // check_key_login, authorized_keys::allows): whether it lets the user in,
    // and the authorized_keys line whose options hold the login, applied by
    // the server as sshd applies them (a forced command, no terminal, no
    // forwarding, the places a forwarding may go, an environment). From a
    // bool, the answer a check gave so far: true lets in with no line,
    // false refuses. A plain value, copied as its members are, a moved-from
    // one refusing; no text form.
    // Its test is explicit and && and || with it are deleted: each would
    // make a bool of it and drop the line (`user == "git" &&
    // keys.allows(user, key)` lets the key in with no line); the forms that
    // keep it: `if (!ok) { return false; } return keys.allows(user, key);`
    // in a function returning authorization, `a ? a : b.allows(user, key)`
    class authorization {
    public:
        // Refused
        authorization() noexcept = default;

        // The bool a check answered so far, of exactly bool (a pointer, an
        // integer or a string is no answer): true lets in with no line
        template<std::same_as<bool> B>
        SGCL_INLINE_HOT authorization(B allowed) noexcept
        : _allowed(allowed) {
        }

        // Let in, held to the line's options that narrow a session (no-pty,
        // no-port-forwarding, no-agent-forwarding, restrict and its
        // widening flags, permitopen, permitlisten, command, environment),
        // for a line the program makes once it decided the key may log in:
        // the server checks none of cert-authority, principals=,
        // expiry-time= and from= on it, which allows() checks. Never the
        // line find() gives: a cert-authority line would let any
        // certificate of its authority in as any user, past its expiry and
        // from any address. A line sshd(8)'s parser refuses lets no one in,
        // the server's on_error told
        SGCL_API explicit authorization(const authorized_keys::entry& line) noexcept;

        // A copy decides as the original; a moved-from one refuses, as a
        // default-constructed one
        authorization(const authorization&) = default;
        authorization& operator=(const authorization&) = default;

        SGCL_INLINE_HOT authorization(authorization&& o) noexcept
        : _allowed(std::exchange(o._allowed, false)), _line(std::exchange(o._line, nullopt)) {
        }

        SGCL_INLINE_HOT authorization& operator=(authorization&& o) noexcept {
            _allowed = std::exchange(o._allowed, false);
            _line = std::exchange(o._line, nullopt);
            return *this;
        }

        // Whether it lets the user in
        SGCL_INLINE_HOT explicit operator bool() const noexcept {
            return _allowed;
        }

        // The line the login is held to; nullopt when it lets in with no
        // line, or refuses
        SGCL_INLINE_HOT const optional<authorized_keys::entry>& line() const noexcept {
            return _line;
        }

        // Each would make a bool of it and drop the line
        template<class T>
        friend void operator&&(const authorization&, const T&) = delete;
        template<class T>
        friend void operator&&(const T&, const authorization&) = delete;
        friend void operator&&(const authorization&, const authorization&) = delete;
        template<class T>
        friend void operator||(const authorization&, const T&) = delete;
        template<class T>
        friend void operator||(const T&, const authorization&) = delete;
        friend void operator||(const authorization&, const authorization&) = delete;

    private:
        bool _allowed = false;
        optional<authorized_keys::entry> _line;
    };

    namespace detail {
        struct AuthorizedKeysState;   // src/net/ssh/authorized_keys_state.h (the library's alone)

        // A line read into an entry; false for a comment, an empty line or
        // one that cannot be read
        SGCL_API bool read_authorized_line(std::string_view line, authorized_keys::entry& out);
    }








}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::net::ssh::authorized_keys) == 8);
    static_assert(alignof(sgcl::net::ssh::authorized_keys) == 8);
    static_assert(sizeof(sgcl::net::ssh::authorized_keys::entry) == 40);
    static_assert(alignof(sgcl::net::ssh::authorized_keys::entry) == 8);
}
#endif
// ABI layout end
