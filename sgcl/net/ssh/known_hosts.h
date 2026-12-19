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
#include <sgcl/io/error.h>
#include <sgcl/net/ssh/keys.h>
#include <sgcl/net/error.h>
#include <sgcl/core/detail/handle_word.h>

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

// OpenSSH's known_hosts file (sshd(8), "SSH_KNOWN_HOSTS FILE FORMAT"): the
// host keys a client trusts, by the names of their hosts. A line is
// "[marker] patterns type base64 [comment]": the patterns a comma's list of
// names with * and ? and a ! in front to exclude, "[host]:port" for a port
// other than 22, or one name hashed ("|1|salt|HMAC-SHA1(salt, name)", what
// ssh-keygen -H writes); the marker @cert-authority for a key that signs
// the hosts' certificates, @revoked for a key never to be taken.
namespace sgcl::inline v1::net::ssh {
    namespace detail {
        enum : uint8_t {
            KnownPlain = 0,
            KnownCertAuthority = 1,
            KnownRevoked = 2,
        };

        struct KnownEntry {
            uint8_t marker = KnownPlain;
            string patterns;
            ssh::public_key key;
        };

        struct KnownHostsState;   // src/net/ssh/known_hosts_state.h (the library's alone)

        // The name a host is known by: "host" on port 22, "[host]:port" on
        // any other
        SGCL_API std::string known_name(std::string_view host, uint16_t port);

        // "|1|salt|hash" against a name
        SGCL_API bool hashed_matches(std::string_view field, std::string_view name);

        // Whether a line's patterns take the name: one of them matches and
        // none of the negated ones does
        SGCL_API bool patterns_match(std::string_view patterns, std::string_view name);

        // "host:port" or "host" (port 22) taken apart, the host in lower
        // case as ssh looks a host up (a hashed line holds the hash of the
        // lower-case name)
        SGCL_API bool host_and_port(std::string_view address, std::string& host, uint16_t& port);

        // Whether a host certificate holds for a host now: of the host
        // type, valid, no critical option (none is defined for hosts, and
        // one not known refuses it), its principals patterns with * and ?
        // over the host (ssh's wildcard principals; an empty list: any)
        SGCL_API bool host_certificate_holds(const certificate& c, std::string_view host, uint64_t now) noexcept;

        inline io::error known_error(net::errc code, std::string_view address, std::string_view what) noexcept {
            return io::error(net::make_error_code(code), "ssh known_hosts", string(std::string(address) + ": " + std::string(what)));
        }

        SGCL_INLINE_HOT bool same_kind(const ssh::public_key& a, const ssh::public_key& b) noexcept {
            return a.type() == b.type();
        }
    }

    // The host keys a client trusts: a handle of one word, its copies the
    // same set, safe from many threads. Loaded from a file (add() then
    // appends to it) or parsed from text
    class known_hosts {
    public:
        // An empty set, of no file
        SGCL_API known_hosts() noexcept;

        // The file of a user's: $HOME/.ssh/known_hosts
        SGCL_API static string default_path() noexcept;

        // The keys of a file (by default the user's); a file that is not
        // there is an empty set, which add() creates.
        // net::errc::invalid_known_hosts for a line marked @revoked or
        // @cert-authority that does not read (its host patterns, a hashed
        // name, its key), or a line of another marker: the error names the
        // file and the line ("<path>:3: a @revoked line whose key does not
        // read"), no byte of the line, and the first such line ends the
        // read (DESIGN 1485). An unmarked line that does not read (a key of
        // a kind not read here, a broken line) is passed over, as OpenSSH
        // passes it, and so is a marked line of a well-formed key of a kind
        // not read here: check() never accepts such a key, so its
        // revocation or its authority decides nothing
        SGCL_API static expected<known_hosts, io::error> load(const string& path = known_hosts::default_path()) noexcept;

        // The keys of a text in the file's format, of no file; `name` what
        // an error points at ("known_hosts:3: ..."), the errors load's
        SGCL_API static expected<known_hosts, io::error> parse(string_view text, string_view name = "known_hosts") noexcept;

        // Whether the key is the host's: "host:port" or "host" (port 22),
        // the name blind to case. A plain key matches a line of the host's
        // names with that key; a host certificate one whose @cert-authority
        // line of the host's names holds the authority that signed it, valid
        // now, for the host (its principals patterns with * and ?), of the
        // host type, with no critical option; or, as ssh retries it, a plain
        // line of the key it certifies. ssh_host_key_revoked for a key (or an authority)
        // a @revoked line names, ssh_host_key_mismatch when the host is
        // known with another key of the same type, ssh_host_key_unknown
        // otherwise; invalid_address for an address that is neither form
        SGCL_API expected<void, io::error> check(string_view address, const ssh::public_key& key) const noexcept;

        // A line for the host and the key added, and appended to the file
        // the set was loaded from (made when it is not there); the name in
        // lower case, hashed as ssh-keygen -H writes it when asked
        SGCL_API expected<void, io::error> add(string_view address, const ssh::public_key& key, bool hashed = false) const noexcept;

        // The lines held, as the file would have them (comments and the
        // lines passed over left out)
        SGCL_API string to_string() const noexcept;

        // The lines held
        SGCL_API size_t size() const noexcept;

        // The file add() appends to; empty for a set parsed from text
        SGCL_API string path() const noexcept;

    private:
        friend struct sgcl::detail::HandleWord;

        SGCL_INLINE_HOT known_hosts(sgcl::detail::FromWord, const tracked_ptr<detail::KnownHostsState>& w) noexcept
        : _s(w) {
        }

        SGCL_INLINE_HOT tracked_ptr<detail::KnownHostsState>& _handle_word() noexcept {
            return _s;
        }

        SGCL_INLINE_HOT const tracked_ptr<detail::KnownHostsState>& _handle_word() const noexcept {
            return _s;
        }

        tracked_ptr<detail::KnownHostsState> _s;
    };
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::net::ssh::known_hosts) == 8);
    static_assert(alignof(sgcl::net::ssh::known_hosts) == 8);
}
#endif
// ABI layout end
