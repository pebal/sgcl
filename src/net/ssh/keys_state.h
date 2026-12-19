//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): the state of the types of
// sgcl/net/ssh/keys.h, which the programs see declared only (DESIGN 571
// point 2; tools/move_bodies.py, HIDDEN)
#include <sgcl/core/detail/api.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/string.h>
#include <sgcl/io/error.h>
#include <sgcl/net/ip.h>

#include <sgcl/net/ssh/keys.h>
#include <sgcl/crypto/error.h>
#include <src/crypto/detail/key_gate.h>
#include <src/net/ssh/detail/keys.h>
#include <memory>
#include <string>
#include <sys/stat.h>

#include <cstdint>
#include <string_view>

namespace sgcl::inline v1::net::ssh {
    namespace detail {
        using sgcl::io::detail::fail;
        using net::detail::parse_port;
        using net::detail::split_host_port;

        inline io::error key_error(crypto::errc code, std::string_view what, const string& path = {}) noexcept {
            return io::error(crypto::make_error_code(code), "ssh key", path.empty() ? string(what) : string(std::string(path.as_string_view()) + ": " + std::string(what)));
        }

        SGCL_INLINE_HOT key_type public_type(KeyKind k) noexcept {
            return key_type(uint8_t(k));
        }
    }
    namespace detail {

        // The plain key of a parsed key's material
        SGCL_API public_key plain_of(const KeyMaterial& m);

        SGCL_INLINE_HOT char lower(char c) noexcept {
            return c >= 'A' && c <= 'Z' ? char(c - 'A' + 'a') : c;
        }

        // A pattern with * and ? over a name, blind to case
        SGCL_API bool glob(std::string_view p, std::string_view s) noexcept;

        // Whether a certificate's critical options are all ones a verifier
        // here holds (PROTOCOL.certkeys: an option it does not know makes
        // the certificate refused): force-command and source-address, each
        // once, on a user certificate; none on a host certificate, for which
        // none is defined
        SGCL_API bool critical_options_known(const certificate& c) noexcept;

        // Whether an address is among source-address's list, addresses and
        // CIDR blocks between commas ("10.0.0.0/8,192.0.2.7"), as sshd
        // matches it: the client's IPv4-mapped address taken as its IPv4 one
        // (the list's entries as written), a client with a zone (a link's)
        // matched by no entry. A list that cannot be read wholly lets no one
        // in, as sshd's
        SGCL_API bool source_address_allows(std::string_view list, const ip_address& from) noexcept;

        // A user certificate as ssh::server takes it before the program's
        // callback: of the user type, valid now, naming principals (sshd
        // refuses a user certificate without them, which a forgotten -n
        // makes a certificate of every user, root's too), its
        // critical options known and source-address (when it has one)
        // holding the client's address. Whether its principals let the
        // user in is the callback's (authorized_keys::allows decides it as
        // sshd does, a cert-authority line's principals="…" among it)
        SGCL_API bool user_certificate_usable(const certificate& c, uint64_t now, const ip_address& from) noexcept;

        SGCL_API uint8_t certificate_permits(const certificate& c) noexcept;

        // A user certificate's force-command, empty when it has none
        SGCL_API string forced_command_of(const certificate& c) noexcept;
    }
    namespace detail {

        // The io::error of a key file's refusal; `rounds`, read_key_file's,
        // names the file's bcrypt_pbkdf rounds when they were refused
        SGCL_API io::error key_file_error(KeyFileError e, std::string_view path, uint32_t rounds = 0) noexcept;
    }
}

namespace sgcl::inline v1::net::ssh {
    namespace detail {
        struct PrivateKeyState {
            std::unique_ptr<KeyPair> key;   // plain: a private key, a secret its holder zeroes (RULES 3.17) (DESIGN 886); its private half read under a use of gate
            // The uses of the private half, published per thread (every use
            // is one synchronous signature or export); close() ends the
            // key's work (DESIGN 1101). kind, public_blob and comment are
            // public facts, read with no use, open or closed
            mutable crypto::detail::ThreadGate gate;

            // The private half destroyed, its bytes zeroed by the keys' own
            // destructors: by close() or the last use after it
            void wipe() const noexcept {
                if (key) {
                    key->ed25519.reset();
                    key->p256.reset();
                    key->p384.reset();
                    key->p521.reset();
                    key->rsa.reset();
                }
            }
        };

        // The closed key's error of an operation (io::errc::closed)
        inline io::error key_closed_error(const char* op) noexcept {
            return io::error(io::errc::closed, op, string("the private key is closed"));
        }
    }
}
