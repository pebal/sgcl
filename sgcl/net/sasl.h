//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/expected.h>
#include <sgcl/io/error.h>
#include <sgcl/net/connection.h>
#include <sgcl/net/error.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/function.h>
#include <sgcl/crypto/secret.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/encoding/base64.h>

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>

// SASL's SCRAM (RFC 5802, RFC 7677): SCRAM-SHA-1 and SCRAM-SHA-256, the
// client's and the server's side, with channel binding (the -PLUS
// mechanisms) to the TLS connection under them, tls-exporter (RFC 9266)
// or tls-server-end-point (RFC 5929). The password never crosses the wire
// and a server keeps only what it needs to check a proof (StoredKey and
// ServerKey); each side proves to the other that it knows the password.
// The mail protocols of the module (imap, pop3, smtp) use these, as
// PostgreSQL's and MongoDB's authentications do.
namespace sgcl::inline v1::net::sasl {
    enum class scram_hash : uint8_t {
        sha1,     // SCRAM-SHA-1 (RFC 5802)
        sha256,   // SCRAM-SHA-256 (RFC 7677)
    };

    // What a SCRAM exchange is bound to, the -PLUS mechanisms'
    enum class channel_binding : uint8_t {
        none,                   // no binding
        tls_exporter,           // RFC 9266: 32 bytes of the TLS exporter, label "EXPORTER-Channel-Binding"
        tls_server_end_point,   // RFC 5929: the hash of the server's certificate
    };

    namespace detail {
        using namespace sgcl::net::detail;

        inline io::error sasl_error(const std::string& what) noexcept {
            return net_error(errc::sasl_failed, "SCRAM", string(std::string_view(what)));
        }

        SGCL_INLINE_HOT size_t hash_size(scram_hash h) noexcept {
            return h == scram_hash::sha1 ? 20 : 32;
        }

        SGCL_API vector<byte> hmac_of(scram_hash h, span<const byte> key, span<const byte> data);

        SGCL_API vector<byte> hash_of(scram_hash h, span<const byte> data);

        // SaltedPassword (RFC 5802 §3) of a SASLprep'd password, read in place
        SGCL_API crypto::secret_bytes salted_password(scram_hash h, std::string_view password, span<const byte> salt, uint32_t iterations);

        SGCL_INLINE_HOT span<const byte> text_bytes(std::string_view s) noexcept {
            return span<const byte>(reinterpret_cast<const byte*>(s.data()), s.size());
        }

        inline std::string b64(const vector<byte>& v) {
            return std::string(encoding::base64::standard.encode(span<const byte>(v.data(), v.size())).as_string_view());
        }

        inline std::string b64(std::string_view s) {
            return std::string(encoding::base64::standard.encode(text_bytes(s)).as_string_view());
        }

        SGCL_API optional<vector<byte>> unb64(std::string_view s);

        // The UTF-8 code points of a text; false for bytes that are not UTF-8
        SGCL_API bool code_points(std::string_view s, std::u32string& out);

        SGCL_API void put_utf8(std::string& out, char32_t c);

        // RFC 3454's C.1.2: the spaces that are not ASCII's
        SGCL_INLINE_HOT bool non_ascii_space(char32_t c) noexcept {
            return c == 0x00A0 || c == 0x1680 || (c >= 0x2000 && c <= 0x200B) || c == 0x202F || c == 0x205F || c == 0x3000;
        }

        // B.1: mapped to nothing
        SGCL_INLINE_HOT bool mapped_to_nothing(char32_t c) noexcept {
            return c == 0x00AD || c == 0x034F || c == 0x1806 || (c >= 0x180B && c <= 0x180D) || (c >= 0x200B && c <= 0x200D) || c == 0x2060 ||
                   (c >= 0xFE00 && c <= 0xFE0F) || c == 0xFEFF;
        }

        // C.2 to C.9 of RFC 4013 §2.3: what a prepared string may not hold
        SGCL_INLINE_HOT bool prohibited(char32_t c) noexcept {
            return c < 0x20 || c == 0x7F || (c >= 0x80 && c <= 0x9F) || c == 0x06DD || c == 0x070F || c == 0x180E || (c >= 0x200C && c <= 0x200F) ||
                   (c >= 0x2028 && c <= 0x202E) || (c >= 0x2060 && c <= 0x2063) || (c >= 0x206A && c <= 0x206F) || c == 0xFEFF ||
                   (c >= 0xFFF9 && c <= 0xFFFD) || (c >= 0x1D173 && c <= 0x1D17A) || (c >= 0xE000 && c <= 0xF8FF) || (c >= 0xF0000) ||
                   (c >= 0xFDD0 && c <= 0xFDEF) || (c & 0xFFFE) == 0xFFFE || (c >= 0x2FF0 && c <= 0x2FFB) || c == 0xE0001 || (c >= 0xE0020 && c <= 0xE007F) ||
                   (c >= 0x0340 && c <= 0x0341);
        }

        // SASLprep (RFC 4013) without its bidirectional check: the spaces
        // that are not ASCII's mapped to ASCII's, the characters mapped to
        // nothing removed, NFKC, the prohibited refused (nullopt). ASCII
        // text as it is, but its controls
        SGCL_API optional<std::string> saslprep(std::string_view s);

        // saslname (RFC 5802 §5.1): "=" as "=3D", "," as "=2C"
        SGCL_API std::string escape_name(std::string_view s);

        SGCL_API optional<std::string> unescape_name(std::string_view s);

        // The attributes of a message, "a=value" parted by commas; the
        // value of the one named, nullopt when it is not there
        SGCL_API optional<std::string_view> attribute(std::string_view msg, char name) noexcept;

        // A nonce: printable ASCII but ',' (RFC 5802 §7), 24 random bytes in base64
        // The key of the salts given to users not known: random, one for the
        // process, so that a name not known gets the same salt every time
        // (a salt that changed would tell it is not known)
        SGCL_API span<const byte> unknown_user_key();

        SGCL_API std::string make_nonce();

        SGCL_INLINE_HOT bool nonce_valid(std::string_view n) noexcept {
            if (n.empty()) {
                return false;
            }
            for (char c : n) {
                if (uint8_t(c) < 0x21 || uint8_t(c) > 0x7E || c == ',') {
                    return false;
                }
            }
            return true;
        }

        inline const char* binding_name(channel_binding b) noexcept {
            return b == channel_binding::tls_exporter ? "tls-exporter" : b == channel_binding::tls_server_end_point ? "tls-server-end-point" : "";
        }

        struct ScramClientState;   // src/net/sasl_state.h (the library's alone)
    }

    // The channel binding data of a TLS connection: tls-exporter (RFC
    // 9266), the 32 bytes of export_keying_material("EXPORTER-Channel-Binding",
    // an empty context), or tls-server-end-point (RFC 5929), the hash of the
    // server's certificate by its signature's hash (SHA-256 for MD5, SHA-1
    // and Ed25519). Both ends of the connection get the same bytes. EINVAL
    // for a connection without TLS, or without a certificate to hash
    SGCL_API expected<vector<byte>, io::error> channel_binding_data(const net::connection& c, channel_binding kind);

    // The name of a mechanism: "SCRAM-SHA-1", "SCRAM-SHA-256", with "-PLUS"
    // for one bound to the channel
    inline string scram_mechanism(scram_hash h, bool plus) noexcept {
        return string(std::string(h == scram_hash::sha1 ? "SCRAM-SHA-1" : "SCRAM-SHA-256") + (plus ? "-PLUS" : ""));
    }

    // What a server keeps of a password (RFC 5802 §3): the salt, the
    // iterations, StoredKey = H(HMAC(SaltedPassword, "Client Key")) and
    // ServerKey = HMAC(SaltedPassword, "Server Key"); never the password.
    // The keys are derived keys, secrets (RULES 3.17): crypto::secret_bytes,
    // zeroed when they go; kept in a managed object (a container, a lookup's
    // closure) their bytes stay there until the cycle that finds it dead, as
    // secret_bytes' do. The text of RFC 5803
    // ("SCRAM-SHA-256$4096:<salt>$<StoredKey>:<ServerKey>") both ways, for a
    // file or a database
    struct scram_credentials {
        scram_hash hash = scram_hash::sha256;
        vector<byte> salt;
        uint32_t iterations = 4096;
        crypto::secret_bytes stored_key;
        crypto::secret_bytes server_key;

        scram_credentials() = default;

        // A copy holds a copy of each key in storage of its own, as a
        // struct holding a secret copies it along (RULES 3.17); a move takes
        // the keys over and leaves the source's empty
        scram_credentials(const scram_credentials& other)
        : hash(other.hash), salt(other.salt), iterations(other.iterations), stored_key(other.stored_key.clone()), server_key(other.server_key.clone()) {
        }

        scram_credentials& operator=(const scram_credentials& other) {
            return *this = scram_credentials(other);
        }

        scram_credentials(scram_credentials&&) noexcept = default;
        scram_credentials& operator=(scram_credentials&&) noexcept = default;

        // Of a password, a new random salt of 16 bytes; the password
        // SASLprep'd (invalid_argument for one it refuses). The password is
        // read where it is given (a secret_text's as_string_view(), a
        // literal); its prepared form and the SaltedPassword lie in wiping
        // storage of the call, zeroed when it returns
        SGCL_API static scram_credentials derive(string_view password, scram_hash h = scram_hash::sha256, uint32_t iterations = 4096);

        SGCL_API static scram_credentials derive(string_view password, scram_hash h, const vector<byte>& salt, uint32_t iterations);

        // "SCRAM-SHA-256$<iterations>:<salt>$<StoredKey>:<ServerKey>" (RFC
        // 5803), base64: the text carries the keys, so it is a secret,
        // written straight into the zeroing storage of a secret_text
        SGCL_API crypto::secret_text to_string() const;

        SGCL_API static expected<scram_credentials, io::error> parse(string_view text) noexcept;
    };

    namespace detail {
        // The SCRAM of a mail protocol's client among what the server
        // offers: SCRAM-SHA-256 before SCRAM-SHA-1, the -PLUS of either over
        // TLS; nullopt when none is offered
        struct ScramPick {
            scram_hash hash = scram_hash::sha256;
            bool plus = false;
            bool plus_offered = false;
        };

        template<class Offered>
        inline optional<ScramPick> pick_scram(Offered&& offered, bool tls, optional<scram_hash> only = nullopt) {
            for (scram_hash h : {scram_hash::sha256, scram_hash::sha1}) {
                if (only && *only != h) {
                    continue;
                }
                const bool plus = offered(std::string(scram_mechanism(h, true).as_string_view()));
                if (tls && plus) {
                    return ScramPick{h, true, true};
                }
                if (offered(std::string(scram_mechanism(h, false).as_string_view()))) {
                    return ScramPick{h, false, plus};
                }
            }
            return nullopt;
        }
    }

    class scram_client;

    namespace detail {
        // The exchange ended without final() (an error, the connection's
        // end, the server's refusal): the prepared password zeroed in the
        // state now, not by its destructor in the sweep (RULES 3.17); nothing
        // once final() has run. From a frame the collector sweeps, a state
        // that dies in the same sweep is left to its own destructor
        SGCL_API void scram_end(const scram_client& c) noexcept;
    }

    class scram_server;

    namespace detail {
        // The server's exchange ended without final() (the client's "*",
        // the connection's end): the user's keys dropped from the state now
        // and the exchange over, not left to the sweep (RULES 3.17); a state
        // that dies in the same sweep is left to its own destructor
        SGCL_API void scram_end(const scram_server& s) noexcept;
    }

    // The client's side of a SCRAM exchange: first() the client-first
    // message, final(server-first) the client-final message with the proof,
    // verify(server-final) the server's signature checked. The messages
    // are the mechanism's own, without SASL's base64 of the protocol around
    // them. A handle of one word, one exchange
    class scram_client {
    public:
        struct options {
            string authzid;                                       // the identity to act as; empty: the user's own
            channel_binding binding = channel_binding::none;      // the -PLUS mechanism: bound to the channel
            vector<byte> binding_data;                            // the channel's data for it (channel_binding_data)
            bool supports_binding = false;                        // binds none, but could (it is over TLS): "y", so that a server that offered -PLUS sees the downgrade
            string nonce;                                         // the client's nonce (tests); empty: 24 random bytes
            // the most iterations a server may ask for: a count past it fails
            // the exchange before any PBKDF2 (a hostile server's i=4294967295
            // would hold the client for minutes)
            uint32_t max_iterations = 1000000;
        };

        // A user and a password, SASLprep'd; an exchange that cannot start
        // (a name or password SASLprep refuses) fails at final(). The password
        // is read here and kept, prepared, in a crypto::secret_text of the
        // exchange's state until final() returns, whatever it answers, or
        // close() ends the exchange, then zeroed. The user is read, not
        // kept: the exchange keeps its SASLprep'd and escaped form
        scram_client(scram_hash h, string_view user, string_view password)
        : scram_client(h, user, password, options()) {
        }

        SGCL_API scram_client(scram_hash h, string_view user, string_view password, const options& o);

        // "SCRAM-SHA-256" or "SCRAM-SHA-256-PLUS", as the options bind it
        SGCL_API string mechanism() const noexcept;

        // The client-first message: the GS2 header, the user, the nonce
        SGCL_API string first() const;

        // The client-final message to the server-first message: the
        // channel's binding, the nonce, the proof. A secret_text (RULES
        // 3.17): the proof with the server's StoredKey gives the ClientKey,
        // so the message is built in wiping storage, zeroed when the caller
        // lets it go. net::errc::sasl_failed for a server-first that is not
        // one (an extension asked for, a nonce not this client's, no salt,
        // iterations not a number, fewer than 1), or a step out of its turn;
        // io::errc::closed after close(). The password is zeroed when it
        // returns, a refusal's way out included
        SGCL_API expected<crypto::secret_text, io::error> final(string_view server_first);

        // The server-final message checked: its signature is the one only
        // a server that knows the password's keys makes.
        // net::errc::sasl_failed for an e= (the server's reason in the
        // message), a signature that is not the one, or a step out of its
        // turn; io::errc::closed after close()
        [[nodiscard]] SGCL_API expected<void, io::error> verify(string_view server_final);

        // Whether verify() took the server's signature
        SGCL_API bool verified() const noexcept;

        // The end of the exchange (RULES 3.17): the prepared password
        // zeroed now, for every copy (they share one state); final() and
        // verify() then answer io::errc::closed, first() its message as
        // before (it holds no secret). A second close() does nothing. One
        // exchange runs on one thread: a close() beside another call of the
        // same exchange on another thread is a race, as two final()s are.
        // A client let go of without final() or close() keeps the password
        // until the collector's sweep runs its state's destructor, which
        // zeroes it
        SGCL_API void close() noexcept;

    private:
        friend void detail::scram_end(const scram_client& c) noexcept;

        tracked_ptr<detail::ScramClientState> _s;
    };

    namespace detail {
        // The client of a pick over the connection: bound to it by
        // tls-exporter for -PLUS, "y" over TLS without it
        SGCL_API expected<scram_client, io::error> client_for(const net::connection& c, const ScramPick& p, const string& user, std::string_view password);

    }

    namespace detail {
        struct ScramServerState;   // src/net/sasl_state.h (the library's alone)
    }

    // The server's side of a SCRAM exchange: first(client-first) the
    // server-first message, final(client-final) the server-final message
    // once the proof is the user's. The user's credentials come from
    // `lookup`; a user it does not know is answered as one it knows (a
    // salt derived from the name), so that a client learns nothing of
    // which users there are. A handle of one word, one exchange
    class scram_server {
    public:
        struct options {
            vector<byte> tls_exporter;            // the channel's data for tls-exporter; empty: the channel cannot be bound so
            vector<byte> tls_server_end_point;    // for tls-server-end-point; empty: not so
            bool plus_offered = false;            // the server offered -PLUS mechanisms ("y" from a client is then a downgrade)
            string nonce;                         // the server's part of the nonce (tests); empty: 24 random bytes
        };

        scram_server(scram_hash h, function<optional<scram_credentials>(const string& user)> lookup)
        : scram_server(h, std::move(lookup), options()) {
        }

        scram_server(scram_hash h, function<optional<scram_credentials>(const string& user)> lookup, const options& o)
        : _s(_state(h, std::move(lookup), o)) {
        }

        // The server-first message to the client-first message.
        // net::errc::sasl_failed for one that is not a client-first (the
        // GS2 header, n=, r=), a binding the channel has none of, "y" from
        // a client the server offered -PLUS to, a step out of its turn;
        // io::errc::closed after close()
        SGCL_API expected<string, io::error> first(string_view client_first);

        // The server-final message ("v=<signature>") to the client-final
        // message when its proof is the user's. net::errc::sasl_failed
        // otherwise, its path the server-final the protocol sends then
        // ("e=invalid-proof", "e=channel-bindings-dont-match",
        // "e=other-error"), or for a step out of its turn; io::errc::closed
        // after close()
        SGCL_API expected<string, io::error> final(string_view client_final);

        // The user of the exchange (once first() read it), and the identity
        // it asked to act as (empty: its own)
        SGCL_API string user() const noexcept;

        SGCL_API string authzid() const noexcept;

        // Whether final() took the proof
        SGCL_API bool authenticated() const noexcept;

        // The end of the exchange (RULES 3.17): the user's StoredKey and
        // ServerKey, held from first() to final(), zeroed now, for every
        // copy; first() and final() then answer io::errc::closed. A second
        // close() does nothing. One exchange runs on one thread: a close()
        // beside another call of the same exchange on another thread is a
        // race. A server let go of between first() and final() without
        // close() keeps the keys until the collector takes its state
        SGCL_API void close() noexcept;

    private:
        friend void detail::scram_end(const scram_server& s) noexcept;

        SGCL_API static tracked_ptr<detail::ScramServerState> _state(scram_hash h, function<optional<scram_credentials>(const string&)> lookup, const options& o);

        tracked_ptr<detail::ScramServerState> _s;
    };

    namespace detail {
        SGCL_API scram_server server_for(const net::connection& c, scram_hash h, bool plus_offered, function<optional<scram_credentials>(const string&)> lookup);
    }
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::net::sasl::scram_credentials) == 216);
    static_assert(alignof(sgcl::net::sasl::scram_credentials) == 8);
    static_assert(sizeof(sgcl::net::sasl::scram_client) == 8);
    static_assert(alignof(sgcl::net::sasl::scram_client) == 8);
    static_assert(sizeof(sgcl::net::sasl::scram_client::options) == 64);
    static_assert(alignof(sgcl::net::sasl::scram_client::options) == 8);
    static_assert(sizeof(sgcl::net::sasl::scram_server) == 8);
    static_assert(alignof(sgcl::net::sasl::scram_server) == 8);
    static_assert(sizeof(sgcl::net::sasl::scram_server::options) == 64);
    static_assert(alignof(sgcl::net::sasl::scram_server::options) == 8);
}
#endif
// ABI layout end
